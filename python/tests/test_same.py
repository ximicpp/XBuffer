"""The same random changes in C++, in Python, and by both in turn on one message that they share: the same images, the same
messages, the same content read. Messages change hands both ways."""
import os
import random
import unittest

import xbuffer

import ops
from kitchen import Kitchen
from peer import Peer, digest, same_ledgers, shared

MOST = 2 ** 31 - 8
FIRST, SEEDS, STEPS = map(int, os.environ.get("XBUFFER_SEEDS", "0 16 128").split())


def borrow(buffer):
    """The image and the name of the error."""
    try:
        return bytes(buffer.borrow()), "ok"
    except xbuffer.OverLimit as error:
        return bytes(error.message), error.code


def pack(buffer):
    try:
        return buffer.pack()
    except xbuffer.OverLimit as error:
        return error.message


class Same(unittest.TestCase):
    def test_random_changes(self):
        over = 0
        for seed in range(FIRST, FIRST + SEEDS):
            checked = seed % 4 == 1
            xbuffer.enable_checks(checked)
            try:
                over += self.one(seed, checked)
            finally:
                xbuffer.enable_checks(False)
        self.assertTrue(over or SEEDS < 16, "the limit was not reached")

    def one(self, seed, checked):
        r = random.Random(seed)
        limit = 6000 + 500 * (seed % 16) if seed % 4 == 3 else MOST
        # The third receives in place. It uses its memory again, so that its images have other blocks.
        cpp, mine, in_place = Peer(limit), Kitchen(limit), Kitchen(limit)
        both, cpp_both = shared(limit, "python" if seed % 2 == 0 else "C++")
        same_ledgers(checked, mine.address, cpp.address, both.address)
        over = 0
        for step in range(STEPS):
            changes = ops.batch(r)
            with self.subTest(seed=seed, step=step, changes=changes):
                ops.make(mine, changes)
                ops.make(in_place, changes)
                cpp.change(changes)
                for change in changes:      # each by one of the two, which work on the same message
                    if r.randrange(2):
                        ops.change(both, *change)
                    else:
                        cpp_both.change([change])

                image, error = borrow(mine)
                cpp_image = cpp.borrow()
                by_cpp = r.randrange(2)
                shared_image = cpp_both.borrow() if by_cpp else borrow(both)[0]
                self.assertEqual(image, cpp_image)
                self.assertEqual(image, shared_image, "the shared image")
                self.assertEqual(error, cpp.error)
                over += error != "ok"
                in_place.tidy()
                self.assertEqual(pack(in_place), cpp.pack())
                self.assertEqual(pack(both), cpp.pack())
                if step % 8 == 0:
                    expected = cpp.digest()
                    self.assertEqual(digest(mine.root), expected)
                    self.assertEqual(digest(xbuffer.to_python(both.root)), expected)
                    self.assertEqual(cpp_both.digest(), expected)
                    message = pack(mine)
                    self.assertEqual(message, cpp.pack())
                    self.assertEqual(message, cpp_both.pack() if by_cpp else pack(both))
                if step % 32 == 31:         # all go on with what another one sends
                    whole = r.randrange(3) == 0
                    trusted = whole or r.randrange(2) == 0
                    from_cpp = cpp.borrow() if whole else cpp.pack()
                    from_mine = borrow(mine)[0] if whole else pack(mine)
                    mine.load(from_cpp, trusted=trusted, limit=MOST)
                    self.assertEqual(cpp.load(from_mine, trusted), "ok")
                    if by_cpp:
                        self.assertEqual(cpp_both.load(from_mine, trusted), "ok")
                    else:
                        both.load(from_cpp, trusted=trusted, limit=MOST)
                    room = in_place.prepare(len(from_cpp), limit=MOST)
                    room[:] = from_cpp
                    in_place.commit(trusted=trusted, limit=MOST)
                    self.assertEqual(digest(mine.root), cpp.digest(), "the content changed on the way")
                    self.assertEqual(digest(in_place.root), cpp.digest(), "the content changed on the way")
        return over

    def test_damaged_messages(self):
        """Python refuses what C++ refuses, for the same reason."""
        r, source, mine, cpp = random.Random(FIRST), Kitchen(), Kitchen(), Peer()
        refused, rounds = 0, SEEDS * STEPS
        for n in range(rounds):
            if n % 64 == 0:
                ops.make(source, ops.batch(r))
            message = bytearray(source.pack())
            for _ in range(r.randrange(1, 4)):
                message[r.randrange(len(message))] ^= 1 << r.randrange(8)
            if r.randrange(16) == 0:
                del message[r.randrange(len(message)):]
            message = bytes(message)
            try:
                mine.load(message, limit=2 ** 26)
                error = "ok"
            except xbuffer.Error as raised:
                error = raised.code
            with self.subTest(message=message):
                self.assertEqual(error, cpp.load(message))
                if error == "ok" and n % 4 == 0:
                    self.assertEqual(digest(mine.root), cpp.digest())
            refused += error != "ok"
        self.assertTrue(rounds // 8 < refused < rounds)


if __name__ == "__main__":
    unittest.main()
