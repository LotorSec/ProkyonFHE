"""Offline format tests. The stage durations below are synthetic placeholders."""
import importlib.util
from pathlib import Path
import unittest


def module(name):
    path=Path(__file__).with_name(name+".py")
    spec=importlib.util.spec_from_file_location(name,path)
    result=importlib.util.module_from_spec(spec)
    spec.loader.exec_module(result)
    return result


parse_events=module("run_profile").parse_events


class ProfileTests(unittest.TestCase):
    lines = "PK_STAGE 17 0 1 2 3 4 5 6 7 28\nPK_STAGE 17 1 7 6 5 4 3 2 1 28"

    def test_two_domains(self):
        self.assertEqual([v[:2] for v in parse_events(self.lines,1,17)], [(17,0),(17,1)])

    def test_order_and_count(self):
        for text in (self.lines.splitlines()[0], self.lines.replace("17 1","17 0"),
                     self.lines+"\n"+self.lines):
            with self.assertRaises(ValueError):
                parse_events(text,1,17)

    def test_invalid_clocks(self):
        for bad in ("nan","inf","-1","5000"):
            with self.assertRaises(ValueError):
                parse_events(self.lines.replace("28",bad),1,17)

    def test_driver_retains_validation(self):
        original=Path(__file__).resolve().parents[1].joinpath("driver6.cpp").read_text()
        # A minimal synthetic wrapper gives the generator exactly its boundary labels.
        hooks=(
            "namespace cheddar {",
            "    SlotToCoeff(main_ct, num_slots, *working_ct, evk_map, min_ks);",
            "  Trace(main_ct, num_slots, (half_degree / num_slots), main_ct, evk_map);",
            "  CoeffToSlot(main_ct, num_slots, main_ct, evk_map, min_ks);",
            "    this->MultImaginaryUnit(ct_conj, ct_conj);",
            "    static const bool paired",
            "    this->Add(res, res, ct_conj);"
        )
        boot, client=module("build_profile").instrument("\n".join(hooks),original)
        for k in range(8):
            self.assertEqual((client+boot).count(f"pk_mark({k});"),1)
        for token in ("sync5();","Clock::now()","valid5(","cc->Copy(recorded,tmp);","square("):
            self.assertEqual(original.count(token), client.count(token))
        self.assertLess(client.index("const auto done_all=Clock::now();"),client.index("events.emit("))


if __name__=="__main__":unittest.main()
