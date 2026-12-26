#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Bounded F25 protocol exploration; this does not execute kernel code."""

import itertools
import unittest
from dataclasses import dataclass


def interleavings(left, right):
    """All order-preserving merges of two disjoint sequences."""
    for left_slots in itertools.combinations(range(len(left) + len(right)), len(left)):
        left_slots = set(left_slots)
        a, b = iter(left), iter(right)
        yield tuple(next(a) if i in left_slots else next(b)
                    for i in range(len(left) + len(right)))


@dataclass
class Handshake:
    epoch: int = 0
    ready: bool = False
    observed_epoch: int | None = None
    armed: bool = False
    wake_pending: bool = False
    result: str | None = None

    def step(self, action, *, recheck=True):
        if action == "observe":
            self.observed_epoch = self.epoch
            if self.ready:
                self.result = "ready"
        elif action == "arm":
            if self.result is None:
                self.armed = True
        elif action == "recheck":
            if self.result is None and recheck and (self.ready or self.epoch != self.observed_epoch):
                self.result = "ready"
        elif action == "block":
            if self.result is None:
                self.result = "woken" if self.wake_pending else "blocked"
        elif action == "publish":
            self.epoch += 1
            self.ready = True
            if self.armed and self.result is None:
                self.wake_pending = True
            elif self.result == "blocked":
                self.result = "woken"
        else:
            raise ValueError(action)


@dataclass
class Wait:
    identity: int
    result: str | None = None

    def commit(self, identity, outcome):
        if identity != self.identity or self.result is not None:
            return False
        self.result = outcome
        return True


class WaitProtocolModelTest(unittest.TestCase):
    def test_publish_at_every_handshake_boundary(self):
        traces = list(interleavings(("observe", "arm", "recheck", "block"), ("publish",)))
        self.assertEqual(len(traces), 5)
        for trace in traces:
            with self.subTest(trace=trace):
                state = Handshake()
                for action in trace:
                    state.step(action)
                self.assertTrue(state.ready)
                self.assertIn(state.result, ("ready", "woken"))

    def test_without_recheck_the_model_exposes_a_lost_wakeup(self):
        trace = ("observe", "publish", "arm", "recheck", "block")
        state = Handshake()
        for action in trace:
            state.step(action, recheck=False)
        self.assertTrue(state.ready)
        self.assertEqual(state.result, "blocked")

    def test_one_terminal_transition_and_stale_identity(self):
        outcomes = ("ready", "cancelled", "closed", "timeout")
        for order in itertools.permutations(outcomes):
            with self.subTest(order=order):
                wait = Wait(identity=42)
                self.assertFalse(wait.commit(41, "ready"))
                self.assertTrue(wait.commit(42, order[0]))
                for late in order[1:]:
                    self.assertFalse(wait.commit(42, late))
                self.assertEqual(wait.result, order[0])
                replacement = Wait(identity=43)
                self.assertFalse(replacement.commit(42, "cancelled"))
                self.assertIsNone(replacement.result)


if __name__ == "__main__":
    unittest.main()
