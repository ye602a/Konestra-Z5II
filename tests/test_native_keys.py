# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
import sys
import unittest
from pathlib import Path
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "emulation"))
import native_menu


class KeyDelivery(unittest.TestCase):
    def send(self, *events):
        stats = native_menu.Trace()
        qmp = Mock()
        qmp.call.side_effect = lambda *a, **kw: stats.monitor(iter(events))
        with patch.object(native_menu.time, "sleep") as delay:
            self.assertTrue(native_menu.Display.key(qmp, stats, "ok"))
        return stats, delay

    def test_transport(self):
        held = b"Z63_MCU: key report sent, held: ok"
        frame = b"Z63_MCU: -> frame 12: family 2 route 2 len 124"
        cap = b"Z63_MCU: further frames not logged"
        stats, delay = self.send(held, frame)
        self.assertEqual(stats.key_frames, 1)
        delay.assert_not_called()
        stats, delay = self.send(cap, held)
        self.assertEqual(stats.dwell, 1)
        delay.assert_called_once_with(.18)
        stats, delay = self.send(cap, b"FXPEER frames=1", held, b"FXSW frame=2 ns=30")
        self.assertEqual(len(stats.clocked), 1)
        delay.assert_not_called()
