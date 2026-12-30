#!/usr/bin/env python3
"""Tests of check-unit-test-parts.py: python3 tools/test_check_unit_test_parts.py"""
import importlib.util
import unittest
from pathlib import Path

spec = importlib.util.spec_from_file_location('parts', Path(__file__).resolve().parent / 'check-unit-test-parts.py')
parts = importlib.util.module_from_spec(spec)
spec.loader.exec_module(parts)

HEADER = '''
class SomeTest : public UnitTest
{
    Q_OBJECT
private slots:
    void init() override;
    void cleanup() override;
    void _one();
    void _two_data();
    void _two();
    // void _old();
    void _three();
private:
    void _helper();
    int _count = 0;
};
'''


class PartsTest(unittest.TestCase):
    def test_the_test_functions_of_a_class(self):
        self.assertEqual(parts.functions_of(HEADER), ['_one', '_two', '_three'])

    def test_each_one_in_exactly_one_part(self):
        self.assertEqual(parts.problems_of('SomeTest', [['_one'], ['_two', '_three']], HEADER), [])
        self.assertEqual(len(parts.problems_of('SomeTest', [['_one'], ['_two']], HEADER)), 1)                   # a new one is left out
        self.assertEqual(len(parts.problems_of('SomeTest', [['_one', '_two'], ['_two', '_three']], HEADER)), 1)  # twice
        self.assertEqual(len(parts.problems_of('SomeTest', [['_one', '_two', '_three', '_gone']], HEADER)), 1)  # no such function
        self.assertEqual(len(parts.problems_of('SomeTest', [['_one', '_two', '_three'], []], HEADER)), 1)       # runs nothing
        self.assertEqual(len(parts.problems_of('SomeTest', [['_helper', '_one', '_two', '_three']], HEADER)), 1)

    def test_the_parts_of_this_repository_are_whole(self):
        self.assertEqual(parts.main([]), 0)


if __name__ == '__main__':
    unittest.main()
