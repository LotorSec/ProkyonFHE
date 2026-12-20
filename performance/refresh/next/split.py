"""Experimental Cheddar v7 full-complex split. Patch a disposable source tree."""
import argparse
from pathlib import Path

SITE = """    this->Add(res, main_ct, ct_conj);
    this->Sub(ct_conj, ct_conj, main_ct);
    this->MultImaginaryUnit(ct_conj, ct_conj);"""

BRANCH = """    static const bool try_split = [] {
      const char* v = std::getenv("PROKYON_FUSE_SPLIT");
      return v && v[0] == '1' && v[1] == 0;
    }();
    if (try_split && !main_ct.HasRx() && !ct_conj.HasRx() &&
        main_ct.GetNP().num_aux_ == 0 &&
        main_ct.GetNumSlots() == ct_conj.GetNumSlots() &&
        main_ct.GetScale() == ct_conj.GetScale()) {
      AssertSameNP(main_ct, ct_conj);
      this->AssertSameScale(main_ct, ct_conj);
      this->MatchResultWith(res, main_ct, ct_conj);
      res.SetNumSlots(main_ct.GetNumSlots());
      res.SetScale(main_ct.GetScale());
      cudaStreamCaptureStatus status;
      AssertTrue(cudaStreamIsCapturing(gpu::stream(), &status) == cudaSuccess,
                 "split capture status");
      const bool captured = status == cudaStreamCaptureStatusActive;
      const bool check = !captured && std::getenv("PROKYON_SPLIT_PREFLIGHT");
      Ct ref, other;
      if (check) {
        this->Add(ref, main_ct, ct_conj);
        this->Sub(other, ct_conj, main_ct);
        this->MultImaginaryUnit(other, other);
      }
      ProkyonSplit(this->param_, res.GetNP(), res.ViewVector(),
                   ct_conj.ViewVector(), main_ct.ConstViewVector(),
                   this->ntt_handler_.ImaginaryUnitConstView(res.GetNP()));
      if (captured) std::cerr << "PROKYON_SPLIT captured" << std::endl;
      if (check) {
        auto same = [&](Ct& a, Ct& b) {
          auto u = a.ViewVector(), v = b.ViewVector();
          for (int j=0; j<2; ++j) {
            auto n = u.at(j).TotalSize();
            AssertTrue(n == v.at(j).TotalSize(), "split size mismatch");
            std::vector<word> x(n), y(n);
            auto copy = [&](word* dst, const word* src) {
              AssertTrue(cudaMemcpyAsync(dst, src, n*sizeof(word), cudaMemcpyDeviceToHost,
                                         gpu::stream()) == cudaSuccess, "split copy");
            };
            copy(x.data(), u.at(j).data());
            copy(y.data(), v.at(j).data());
            AssertTrue(cudaStreamSynchronize(gpu::stream()) == cudaSuccess && x == y,
                       "split output differs from original");
          }
        };
        same(ref, res);
        same(other, ct_conj);
        std::cerr << "PROKYON_SPLIT exact" << std::endl;
      }
    } else {
""" + "\n".join("  " + line for line in SITE.splitlines()) + """
    }"""

SIG = """void ProkyonSplit(const Parameter<word>& p, const NPInfo& np,
                  std::vector<DvView<word>> real, std::vector<DvView<word>> imag,
                  std::vector<DvConstView<word>> main, DvConstView<word> unit)"""
PROTO = "template <typename word>\n" + SIG

KERNEL = """
namespace kernel {
template <typename word>
__global__ void ProkyonSplit(OutputPtrList<word, 2> real,
                            OutputPtrList<word, 2> imag,
                            InputPtrList<word, 2> main,
                            const word* primes, const make_signed_t<word>* inv,
                            const word* unit) {
  const int i = blockIdx.x * blockDim.x + threadIdx.x;
  const int lg = cm_log_degree(), k = i >> lg;
  const word q = basic::StreamingLoadConst(primes + k);
  const auto qi = basic::StreamingLoadConst(inv + k);
  word psi = basic::StreamingLoadConst(unit + (k << lg));
  if (i & (1 << (lg - 1))) psi = q - psi;
#pragma unroll
  for (int j = 0; j < 2; ++j) {
    const word x = basic::StreamingLoad(main.ptrs_[j] + i);
    const word y = basic::StreamingLoad(imag.ptrs_[j] + i);
    real.ptrs_[j][i] = basic::Add(basic::Add(word(0), x, q), y, q);
    imag.ptrs_[j][i] = basic::MultMontgomery(basic::Sub(y, x, q), psi, q, qi);
  }
}
} // namespace kernel

""" + PROTO + """ {
  const int n = np.GetNumQ() * p.degree_;
  AssertTrue(np.num_aux_ == 0 && n > 0 && n % vr5ElemThreads == 0 &&
             unit.QSize() >= n, "ProkyonSplit: invalid modulus layout");
  for (int j = 0; j < 2; ++j) {
    for (const auto* v : {&real.at(j), &imag.at(j)})
      AssertTrue(v->QSize() == n && v->TotalSize() == n,
                 "ProkyonSplit: invalid output view");
    AssertTrue(main.at(j).QSize() == n && main.at(j).TotalSize() == n,
               "ProkyonSplit: invalid input view");
  }
  kernel::ProkyonSplit<word><<<n / vr5ElemThreads, vr5ElemThreads, 0, gpu::stream()>>>(
      OutputPtrList<word, 2>(real), OutputPtrList<word, 2>(imag),
      InputPtrList<word, 2>(main), p.GetPrimesPtr(np), p.GetInvPrimesPtr(np),
      unit.data());
}
""" + "".join("template " + SIG.replace("word", t) + ";\n" for t in ("uint32_t", "uint64_t"))


def patch(root):
    boot = root / "src/extension/BootContext.cpp"
    elem = root / "src/core/ElementWise.cu"
    b, e = boot.read_text(), elem.read_text()
    decl, inst = "void VR7TwinMark(int);", "// explicit instantiation"
    if ("ProkyonSplit" in b + e or b.count(SITE) != 1 or b.count(decl) != 1
            or e.count(inst) != 1 or "vr5ElemThreads" not in e):
        raise ValueError("Expected an unpatched v7 Cheddar work tree")
    elem.write_text(e.replace(inst, KERNEL + "\n" + inst))
    boot.write_text(b.replace(decl, PROTO + ";\n" + decl).replace(SITE, BRANCH))


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("cheddar", type=Path)
    patch(cli.parse_args().cheddar)
