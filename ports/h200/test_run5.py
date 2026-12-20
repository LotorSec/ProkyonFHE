import unittest
from pathlib import Path
from cycle5 import driver
class TestDriver(unittest.TestCase):
    def setUp(self):
        self.lab=Path(__file__).resolve().parent
    def test_correct_executable(self):
        text=(self.lab/'cycle_trials.py').read_text()
        self.assertIn("exe=Path('cheddar/build/cycle5')",text)
        self.assertIn("wrong domain",text)
        self.assertIn("incomplete wall timings",text)
        self.assertEqual(driver((self.lab/'cheddar_driver.cpp').read_text()),(self.lab/'cycle_driver.cpp').read_text())
        self.assertIn("target=base/'cycle5'",(self.lab/'cycle_link.py').read_text())
        self.assertIn('Testbed32.ProkyonFHE',text)
        self.assertIn('TEST_P(Testbed32,ProkyonFHE)',(self.lab/'cycle_driver.cpp').read_text())
if __name__=='__main__':unittest.main()
