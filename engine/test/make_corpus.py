#!/usr/bin/env python3
"""Writes a C++ header with messages packed by pymavlink: MAVLink 1 and 2, with a signature, with zeros cut off."""
import pathlib
import sys

from pymavlink.dialects.v10 import ardupilotmega as v1
from pymavlink.dialects.v20 import ardupilotmega as v2


def messages(dialect):
    mav = dialect.MAVLink(None, srcSystem=1, srcComponent=1)
    yield mav, mav.heartbeat_encode(2, 3, 81, 0x01020304, 4, 3)
    yield mav, mav.param_value_encode(b'WP_ACC', 2.5, 9, 1359, 17)
    yield mav, mav.statustext_encode(6, b'\xfd\xfe looks like a start')
    yield mav, mav.global_position_int_encode(1000, 426600000, 446400000, 1750000, 10000, -5, 0, 7, 36000)
    yield mav, mav.command_ack_encode(0, 0)       # MAVLink 2: only one byte of zeros is left


def main():
    entries = []
    for name, dialect in (('1', v1), ('2', v2)):
        for sequence, (mav, message) in enumerate(messages(dialect)):
            mav.seq = 250 + sequence
            entries.append((name, message, message.pack(mav)))
    signed = v2.MAVLink(None, srcSystem=1, srcComponent=1)
    signed.signing.sign_outgoing, signed.signing.secret_key, signed.signing.timestamp = True, b'k' * 32, 1
    message = signed.heartbeat_encode(2, 12, 81, 7, 4, 3)
    entries.append(('2 signed', message, message.pack(signed)))
    lines = ['#pragma once', '#include <cstdint>', '#include <vector>',
             'struct Packed { const char *name; uint32_t id; uint8_t sequence; std::vector<uint8_t> data; };',
             'inline const std::vector<Packed> corpus = {']
    lines += [f'    {{"{m.get_type()}, MAVLink {name}", {m.get_msgId()}, {m.get_seq()}, {{{", ".join(map(str, data))}}}}},'
              for name, m, data in entries]
    pathlib.Path(sys.argv[1]).write_text('\n'.join(lines + ['};', '']))


main()
