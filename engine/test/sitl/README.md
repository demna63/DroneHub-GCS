# The link of the engine with a real autopilot

`run_link.py` drives `dh-engine` as `tools/sitl/run.py` drives the app, with the same simulators, versions and proxy
(`tools/sitl` is imported, not copied).

```bash
engine/test/sitl/run_link.py engine/build/dh-engine --arducopter ardupilot/build/sitl/bin/arducopter [--instance 7] [link-cut ...]
```

| Scenario | What must hold |
|---|---|
| `link-found` | the vehicle is found once, with the type and mode that it says on another link; a request is answered; nothing but the heartbeat and the request is sent; the plain `connect` is refused |
| `link-heartbeat` | once a second from 255/190, and nothing else |
| `link-delay` | 300 to 400 ms each way: the vehicle is not lost, a request is answered |
| `link-disorder` | messages that come twice or behind later ones are counted once and none as lost |
| `link-cut` | lost 3.5 s after the last heartbeat, back within 5 s as the same vehicle; after 6 s and after 13 s without a link |
| `link-one-way` | only the way from the vehicle breaks, for 31 s: the heartbeat goes on, and the vehicle still answers a command |

How much is lost is checked only in the unit tests: the proxy loses the first transmission of a message, not a share of all.

## Commands of `dh-engine`

One JSON object per line on stdin, one answer per line on stdout after `DRIVER `. The first line comes by itself.

| Command | Answer |
|---|---|
| `{"cmd":"connect_link","udp_port":14560}` | `{"ok":true,"link":1}`: the port is open. The vehicle comes in `state` |
| `{"cmd":"state"}` | `time`, `vehicles`, and all `events` since the start with their times |
| `{"cmd":"request_message","system":1,"message":148}` | `ok` when the vehicle has sent that message, within 5 s |
| `{"cmd":"quit"}` | `ok`; the program ends with 0 |

`connect` promises the parameters and the plan too (`tools/sitl/README.md`). The engine has neither yet and refuses it.
