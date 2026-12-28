#include <doctest.h>

#include "Sequence.h"

using dh::Sequence;

namespace {
void add(Sequence &sequence, std::initializer_list<int> numbers)
{
    for (const int number : numbers) {
        sequence.add(uint8_t(number));
    }
}
} // namespace

TEST_CASE("nothing is lost, also when the number starts again")
{
    Sequence sequence;
    for (int i = 0; i < 1000; ++i) {
        sequence.add(uint8_t(200 + i));
    }
    CHECK(sequence.received() == 1000);
    CHECK(sequence.lost() == 0);
}

TEST_CASE("gaps are counted, also over 255")
{
    Sequence sequence;
    add(sequence, {10, 11, 14, 15});
    CHECK(sequence.lost() == 2);
    Sequence over;
    add(over, {254, 1});
    CHECK(over.lost() == 2);
    CHECK(over.received() == 2);
}

TEST_CASE("every tenth message is lost, for a long time")
{
    Sequence sequence;
    for (int i = 0; i < 10000; ++i) {
        if (i % 10 != 5) {
            sequence.add(uint8_t(i));
        }
    }
    CHECK(sequence.received() == 9000);
    CHECK(sequence.lost() == 1000);
}

TEST_CASE("a message that comes late is not lost, one that comes twice counts once")
{
    Sequence sequence;
    add(sequence, {1, 2, 5, 3, 4, 6});
    CHECK(sequence.received() == 6);
    CHECK(sequence.lost() == 0);
    add(sequence, {6, 6, 3, 7, 4, 8});
    CHECK(sequence.received() == 8);
    CHECK(sequence.lost() == 0);
}

TEST_CASE("an old copy does not hide a loss")
{
    Sequence sequence;
    add(sequence, {1, 2, 4, 2, 1, 5});
    CHECK(sequence.received() == 4);
    CHECK(sequence.lost() == 1);
}

TEST_CASE("a gap of the last round does not count as filled in this one")
{
    Sequence sequence;
    for (int i = 0; i < 600; ++i) {
        if (i != 10) {
            sequence.add(uint8_t(i));
        }
    }
    CHECK(sequence.received() == 599);
    CHECK(sequence.lost() == 1);
}

TEST_CASE("the sender starts again")
{
    Sequence sequence;
    for (int i = 0; i < 100; ++i) {
        sequence.add(uint8_t(i));
    }
    for (int i = 0; i < 100; ++i) {
        sequence.add(uint8_t(i));
    }
    CHECK(sequence.lost() == 0);
    CHECK(sequence.received() >= 180);
}

TEST_CASE("after a break nothing is guessed")
{
    Sequence sequence;
    add(sequence, {1, 2, 3});
    sequence.restart();
    add(sequence, {90, 91});
    CHECK(sequence.received() == 5);
    CHECK(sequence.lost() == 0);
}
