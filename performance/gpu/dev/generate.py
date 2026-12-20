"""Reuse the exact Phase 2 circuit. Each new GPU ciphertext batches four tiles."""
from pathlib import Path
root=Path(__file__).resolve().parent
s=(root/'spread'/'act.cpp').read_text()
body=s[s.index('  C final_product'):s.index('  V affine(')]
body=body.replace('MemoryPoolHandle::ThreadLocal()', 'scratch()')
body=body[:body.index('    // Match eight cores')]+body[body.index('#pragma omp parallel',body.index('    // Match eight cores')):]
body='\n'.join(line for line in body.splitlines() if not line.startswith('#pragma omp'))
from point_ops import point_ops
body=point_ops(body)
(root/'circuit.inc').write_text(body+'\n')
(root/'baseline.inc').write_text(s[:s.index('int main(')])
main=s[s.index("int main("):s.index("  auto first = worker.run(")]
main=main.replace("check(argc == 3);","check(argc == 5);").replace('rows > 0 && rows <= 32768','rows == 32768')
main=main.replace('  const bool norm_first = std::getenv("VR_NORM_FIRST") != nullptr;','')
main=main.replace('  V in(4 * nt);','  auto sealInputs=[&](){\n  V in(4 * nt);').replace('  double t2 = now();','  return in;\n  };\n  V in=sealInputs();\n  double t2 = now();')
(root/'main.cpp').write_text('#include <sstream>\n#include "baseline.inc"\n#include "engine.hpp"\n'+main+(root/'test.inc').read_text())
