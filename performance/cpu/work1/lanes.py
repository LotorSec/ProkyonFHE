"""Generate the one-request owner with two reusable column lanes.
Run on the release's generated owner.cpp in a separate build tree.
"""
import sys
from pathlib import Path
source=Path(sys.argv[1]).read_text()
def rep(old,new):
    global source
    if source.count(old)!=1: raise RuntimeError(old)
    source=source.replace(old,new)
rep("struct Client {",Path(__file__).with_name('lanes.inc').read_text()+"""
struct Client {
  // Private buffers only. Every slot is overwritten before encoding.
  array<vector<uint64_t>,3> column_values;
  vector<uint64_t> decoded;
""")
rep("    vector<uint64_t> vals(N);","    auto &vals=column_values[col];\n    vals.resize(N);")
rep("    vector<uint64_t> clear;","    auto &clear=decoded;")
rep("  void build(const Buffer &raw, uint8_t *out, Columns &inputs, Lane &first, Lane &second, Worker *early=nullptr) {",
"""  template<class PackingLane>
  void build(const Buffer &raw, uint8_t *out, Columns &inputs, PackingLane &first, PackingLane &second, Worker *early=nullptr) {""")
rep("    auto a = first.submit([&] { finish(0); });", """    if constexpr (is_same_v<PackingLane,ColumnLane>) {
      auto left = [&]{finish(0);};
      auto right = [&]{finish(1);};
      // Start the lane sharing a core with the worker first. It sends
      // the early doorbell once its entire column is published.
      second.start(right);
      bool active = false;
      exception_ptr here;
      try {
        first.start(left);
        active = true;
        finish(2);
      } catch (...) { here=current_exception(); }
      auto a = active ? first.finish() : nullptr;
      auto b = second.finish();
      if (here) rethrow_exception(here);
      if (a) rethrow_exception(a);
      if (b) rethrow_exception(b);
    } else {
    auto a = first.submit([&] { finish(0); });""")
rep("      if (b.valid()) b.wait();\n      throw;\n    }","      if (b.valid()) b.wait();\n      throw;\n    }\n    }")
rep("  Lane a(1, 1), b(1, 2);","  ColumnLane a(1), b(2);")
Path(sys.argv[2]).write_text(source)
