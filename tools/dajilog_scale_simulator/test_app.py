import os
import pty
import unittest
from unittest.mock import patch

os.environ["QT_QPA_PLATFORM"] = "offscreen"
from app import QApplication, Window, CanFrame, encode_frame, packet


class TestScale(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.app = QApplication([])

    def setUp(self):
        self.w = Window()
        self.addCleanup(self.w.close)

    def test_demo(self):
        w = self.w
        for op in [16, 18, 17]:
            w.send(op)
        w.load.setValue(10000)
        w.tick()
        w.send(19)
        w.send(20)
        self.assertEqual(w.values["CAN"]["cmd_err"], -22)
        w.send(22)
        w.send(20)
        self.assertEqual(w.values["CAN"]["cal"], "IDLE")
        self.assertEqual(w.values["CAN"]["net_mg"], 10000000)

    @patch("app.SERIAL_BAUDRATE", 115200)
    def test_ports(self):
        w = self.w
        w.mode.setCurrentIndex(1)
        ports = {}
        for key in ("USB", "CAN"):
            master, slave = pty.openpty()
            self.addCleanup(os.close, master)
            self.addCleanup(os.close, slave)
            ports[key] = master
            box = w.select[key]
            box.addItem(os.ttyname(slave))
            box.setCurrentIndex(box.count() - 1)
            w.toggle(key)
            self.assertIn(key, w.ports, w.log.toPlainText())
        w.send(17)
        import select

        self.assertTrue(select.select([ports["CAN"]], [], [], 1)[0])
        self.assertIn(
            bytes.fromhex("01 11 01 00 80 96 98 00"), os.read(ports["CAN"], 128)
        )
        os.write(ports["USB"], b"SCALE raw=100 stable=0 net_mg=-3000\r\n")
        os.write(ports["CAN"], encode_frame(CanFrame(0x322, packet(129, 1, -4000))))
        os.write(ports["CAN"], encode_frame(CanFrame(0x321, packet(130, 1, 0, 3))))
        import time

        time.sleep(0.05)
        w.tick()
        self.assertIsNone(w.pending)
        self.assertEqual(w.values["USB"]["net_mg"], "-3000")
        self.assertEqual(w.values["CAN"]["net_mg"], -4000)


if __name__ == "__main__":
    unittest.main()
