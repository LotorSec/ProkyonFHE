// Four-feature CKKS activation benchmark. Only the owner holds a secret key.
// Columns and row tiles are independent. No rotations or bootstrapping.
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <omp.h>
#include <sched.h>
#include <seal/seal.h>
#include <stdexcept>
#include <sys/resource.h>
using namespace seal;
using namespace std;
using C = Ciphertext;
using V = vector<C>;
using D = vector<double>;
constexpr size_t degree=16384,slots=degree/2;
constexpr int bits=46,depth=7,top=50,aux=50;
constexpr double S=double(1ULL<<bits);
void check(bool ok) {
  if (!ok)
    throw runtime_error("activation contract violated");
}
double now() {
  return chrono::duration<double>(
             chrono::steady_clock::now().time_since_epoch())
      .count();
}
D read_vec(string p, size_t n) {
  D x(n);
  ifstream f(p, ios::binary);
  check(bool(f.read((char *)x.data(), 8 * n)) && f.peek() == EOF);
  return x;
}
void write_vec(string p, const D &x) {
  ofstream f(p, ios::binary);
  check(bool(f.write((const char *)x.data(), 8 * x.size())));
  f.close();
  check(bool(f));
}
#include <atomic>
struct Compute {
  std::atomic<int> switches{0};
  void reduce(C &x) {
    ev.relinearize_inplace(x,keys,scratch());
    switches.fetch_add(1,std::memory_order_relaxed);
  }
  const SEALContext &ctx;
  const RelinKeys &keys;
  Evaluator ev;
  CKKSEncoder enc;
  Compute(const SEALContext &c, const RelinKeys &r)
      : ctx(c), keys(r), ev(ctx), enc(ctx) {}
  static MemoryPoolHandle scratch() { return MemoryPoolHandle::ThreadLocal(); }
  double prime(const C &x) {
    return double(ctx.get_context_data(x.parms_id())
                      ->parms()
                      .coeff_modulus()
                      .back()
                      .value());
  }
  C shift(C x, double a) {
    Plaintext p(scratch());
    enc.encode(a, x.parms_id(), x.scale(), p, scratch());
    ev.add_plain_inplace(x, p);
    return x;
  }
  C sum(const V &x, int offset = 0) {
    C r = x.at(offset);
    for (int i = 1; i < 4; i++)
      ev.add_inplace(r, x.at(i + offset));
    return r;
  }
  C raw_square(const C &x) {
    C y;
    ev.square(x, y, MemoryPoolHandle::ThreadLocal());
    return y;
  }
  C weighted(C x, double a, double scale) {
    Plaintext p(scratch());
    enc.encode(a, x.parms_id(), scale / x.scale(), p, scratch());
    ev.multiply_plain_inplace(x, p, scratch());
    check(abs(x.scale() / scale - 1) < 1e-12);
    x.scale() = scale;
    return x;
  }
  C final_product(C x, const C &y) {
    // Terminal decode consumes the product directly. No further multiply.
    ev.mod_switch_to_inplace(x, y.parms_id(), scratch());
    ev.multiply_inplace(x, y, MemoryPoolHandle::ThreadLocal());
    return x; // terminal ciphertext size varies by mode
  }
  // Four real columns per tile. The compiled coefficients are public.
  V layernorm(const V &in) {
    // Degree-12 weighted minimax approximation of 1/sqrt(t+.625).
    // For y=t^2+h*t, share y^2 across three monic quartics and
    // add a quadratic residual. See fit.py for the public coefficient search.
    static constexpr double a[] = {-0.089398370605108787,243.51428339381988,0.1862467953350958,0.17120975791858856,-0.0093831739018591306,-0.40333105695119903,0.0094698150437927744,0.20425522191050546,-0.0022841250309268884,-0.24752533465039403,-0.060789430767385445,0.015764456051251263,-0.0013270520969373945,0.0050778956812460689};
    const int tiles = static_cast<int>(in.size()) / 4;
    auto start = ctx.first_context_data();
    // Parallelize independent contrasts and quartic terms across tiles.
    start=start->next_context_data()->next_context_data();
    V out(in.size()),cols(in.size()),w(3*tiles),sq(tiles),t(tiles),leaves(3*tiles),group(3*tiles);
#pragma omp parallel
    {
#pragma omp for schedule(static)
    for(int i=0;i<int(in.size());i++)ev.mod_switch_to(in[i],start->parms_id(),cols[i],scratch());
#pragma omp for schedule(static)
    for(int tile=0;tile<tiles;tile++) {
      auto base=cols.data()+4*tile;
      auto contrast=w.data()+3*tile;
      C ab,cd,x,y;
      ev.add(base[0],base[1],ab);ev.sub(base[0],base[1],x);
      ev.add(base[2],base[3],cd);ev.sub(base[2],base[3],y);
      ev.sub(ab,cd,contrast[0]);
      ev.add(x,y,contrast[1]);ev.sub(x,y,contrast[2]);
    }
#pragma omp for schedule(static)
    for(int i=0;i<int(w.size());i++){
      auto &u=w[i];u.scale()*=4;
      group[i]=raw_square(u);
    }
#pragma omp for schedule(static)
    for(int j=0;j<tiles;j++){
      C v=move(group[3*j]);
      ev.add_inplace(v,group[3*j+1]);ev.add_inplace(v,group[3*j+2]);
      reduce(v);
      ev.add_inplace(v,v);
      ev.add_inplace(v,v);
      v.scale()*=4;
      ev.rescale_to_next_inplace(v,scratch());
      t[j]=shift(move(v),1e-5-.625);
      C y=raw_square(t[j]);
      ev.add_inplace(y,weighted(t[j],a[0],y.scale()));
      reduce(y);
      ev.rescale_to_next_inplace(y,scratch());
      ev.mod_switch_to_inplace(t[j],y.parms_id(),scratch());
      sq[j]=move(y);
    }
#pragma omp for schedule(static)
    for(int j=0;j<tiles;j++){
      group[j]=raw_square(sq[j]);reduce(group[j]);
    }
#pragma omp for schedule(static)
    for(int i=0;i<3*tiles;i++){
      int j=i/3, k=2+3*(i%3);
      C x=weighted(sq[j],a[k],group[j].scale());
      ev.add_inplace(x,group[j]);
      ev.add_inplace(x,weighted(t[j],a[k+1],x.scale()));
      // Keep the unamplified output contrast. Allocate the extra
      // precision to the quartic factors most sensitive to rounding.
      if(i%3==0) {
        C twice;
        ev.add(x,x,twice);
        ev.add_inplace(x,twice);
      }
      if(i%3==2)ev.add_inplace(x,x);
      ev.add_inplace(x,x);x.scale()*=2.;
      ev.rescale_to_next_inplace(x,scratch());
      if(i%3==0)x.scale()*=3.;
      if(i%3==2)x.scale()*=2.;
      leaves[i]=shift(move(x),a[k+2]);
    }
#pragma omp for schedule(static)
    for(int tile=0;tile<tiles;tile++){
      auto &last=leaves[3*tile+2];
      auto &left=leaves[3*tile];
      ev.multiply_inplace(left,leaves[3*tile+1],scratch());
      reduce(left);

      ev.multiply_inplace(last,left,scratch());
      ev.mod_switch_to_inplace(sq[tile],last.parms_id(),scratch());
      ev.mod_switch_to_inplace(t[tile],last.parms_id(),scratch());
      ev.add_inplace(last,weighted(move(sq[tile]),a[11],last.scale()));
      ev.add_inplace(last,weighted(move(t[tile]),a[12],last.scale()));
      last=shift(move(last),a[13]);
      ev.rescale_to_next_inplace(last,scratch());
      last.scale()/=a[1];
    }
#pragma omp for schedule(static)
    for(int i=0;i<3*tiles;i++)w[i]=final_product(move(w[i]),leaves[3*(i/3)+2]);
#pragma omp for schedule(static)
    for(int tile=0;tile<tiles;tile++){
      auto terms=w.data()+3*tile;
      C bc, bmc;
      ev.add(terms[1], terms[2], bc);
      ev.sub(terms[1], terms[2], bmc);
      ev.add(terms[0], bc, out[4 * tile]);
      ev.sub(terms[0], bc, out[4 * tile + 1]);
      ev.sub(bmc, terms[0], out[4 * tile + 2]);
      ev.add(terms[0], bmc, out[4 * tile + 3]);
      ev.negate_inplace(out[4 * tile + 3]);
    }
    }
    return out;
  }


  // Form y=(x+r)^2+s and two monic quartics. The residual is constant.
  C shifted_pair(const C &x, const double *a){
    C u=raw_square(shift(x,a[0]));
    ev.rescale_to_next_inplace(u,scratch());
    reduce(u);
    u=shift(move(u),a[1]);
    C z=x;
    ev.mod_switch_to_inplace(z,u.parms_id(),scratch());
    C q=raw_square(u);
    reduce(q);
    C l=weighted(z,a[2],q.scale());
    ev.add_inplace(l,q);
    ev.rescale_to_next_inplace(l,scratch());
    l=shift(move(l),a[3]);
    C r=weighted(move(z),a[4],q.scale());
    ev.add_inplace(r,q);
    ev.add_inplace(r,weighted(move(u),a[5],q.scale()));
    ev.rescale_to_next_inplace(r,scratch());
    r=shift(move(r),a[6]);
    ev.multiply_inplace(l,r,scratch());
    ev.rescale_to_next_inplace(l,scratch());
    l=shift(move(l),a[7]);
    l.scale()/=a[10];
    return l;
  }
  C projected_reciprocal(const C &x, const double *a) {
    C u=raw_square(x);
    ev.rescale_to_next_inplace(u,scratch());
    reduce(u);
    C v=raw_square(u);
    ev.add_inplace(v,weighted(u,2*a[2]-a[1]*a[1],v.scale()));
    ev.rescale_to_next_inplace(v,scratch());
    reduce(v);
    v=shift(move(v),a[2]*a[2]);
    C l=shift(x,a[0]);
    ev.mod_switch_to_inplace(l,v.parms_id(),scratch());
    ev.multiply_inplace(v,l,scratch());
    ev.rescale_to_next_inplace(v,scratch());
    // The last product needs no further operations before output.
    ev.negate_inplace(v);
    v.scale()/=-a[5];
    return v;
  }
  V run(const V &in,const D &coef,bool soft){
    if (!soft)
      return layernorm(in);
    int n = int(in.size());
    V h(n), inv(n / 4), out(n);
    V total(n/4),means(n/4);
    // Match eight cores to four tiles. One worker per tile evaluates the
    // reciprocal, its partner prepares the three independent numerators.
    // Pre-switch them during that work. A second loop distributes 12 products.
#pragma omp parallel
    {
#pragma omp for schedule(static)
      for (int j=0;j<n/4;j++) total[j]=sum(in,4*j);
#pragma omp for schedule(static)
      for (int i=0;i<n;i++) {
        ev.add(in[i],in[i],h[i]);
        ev.add_inplace(h[i],h[i]);
        ev.sub_inplace(h[i],total[i/4]);
        h[i].scale()*=4.;
        h[i]=shifted_pair(h[i],coef.data());
      }
#pragma omp for schedule(static)
      for (int j=0;j<n/4;j++) {
        means[j]=sum(h,4*j);
        reduce(means[j]);
        means[j].scale()*=4.;
      }
#pragma omp for schedule(static,1)
      for (int k=0;k<n/2;k++) {
        int j=k/2;
        if ((k&1)==0) {
          inv[j]=projected_reciprocal(shift(means[j],-1.33775),coef.data()+11);
        } else {
          auto level=ctx.get_context_data(means[j].parms_id());
          for(int m=0;m<3;m++)level=level->next_context_data();
          for(int r=4*j;r<4*j+3;r++) {
            auto &v=h[r];
            ev.add_inplace(v,v);
            ev.add_inplace(v,v);
            v.scale()*=4.;
            ev.sub_inplace(v,means[j]);
            ev.mod_switch_to_inplace(v,level->parms_id(),scratch());
          }
        }
      }
#pragma omp for schedule(static,1)
      for(int r=0;r<3*(n/4);r++) {
        int j=r/3, i=4*j+r%3;
        check(h[i].parms_id()==inv[j].parms_id());
        ev.multiply_inplace(h[i],inv[j],scratch());
        out[i]=shift(move(h[i]),.25);
      }
#pragma omp for schedule(static)
      for (int j=0;j<n/4;j++) {
        C fourth=out[4*j];
        ev.add_inplace(fourth,out[4*j+1]);
        ev.add_inplace(fourth,out[4*j+2]);
        ev.negate_inplace(fourth);
        out[4*j+3]=shift(move(fourth),1.);
      }
    }
    return out;
  }
  V affine(const V &in) {
    V y(in.size());
#pragma omp parallel for schedule(static)
    for (int i = 0; i < int(in.size()); i++) {
      auto v = weighted(in[i], .5, S * prime(in[i]));
      ev.rescale_to_next_inplace(v, scratch());
      y[i] = shift(move(v), -.125);
    }
    return y;
  }
};
int main(int argc, char **argv) try {
  check(argc == 3);
  size_t rows = stoul(argv[1]);
  string dir = string(argv[2]) + "/";
  check(rows > 0 && rows <= 32768);
  auto input = read_vec(dir + "input", rows * 4),
       coeff = read_vec(dir + "coefs", 17);
  int nt = int((rows + slots - 1) / slots);
  vector<int> mods(depth, bits);
  mods.insert(mods.begin(), top);
  mods.push_back(aux);

  mods[1]=top; mods[2]=top; mods[0]=54; mods.back()=54;
  vector<int> team(omp_get_max_threads(), -1);
#pragma omp parallel
  {
    team[omp_get_thread_num()] = sched_getcpu();
  }
  double t0 = now();
  EncryptionParameters p(scheme_type::ckks);
  p.set_poly_modulus_degree(degree);
  p.set_coeff_modulus(CoeffModulus::Create(degree, mods));
  SEALContext ctx(p, true, sec_level_type::tc128);
  check(ctx.parameters_set());
  KeyGenerator key(ctx);
  PublicKey pub;
  key.create_public_key(pub);
  RelinKeys r;
  key.create_relin_keys(r);
  Compute worker(ctx, r);
  Encryptor encrypt(ctx, pub);
  Decryptor decrypt(ctx, key.secret_key());
  CKKSEncoder codec(ctx);
  double t1 = now();
  const bool norm_first = std::getenv("VR_NORM_FIRST") != nullptr;
  // The centered vector has scale four times its encoding scale.
  // After three rescalings, scale = centered_scale^8/(q0^4 * q1^2 * q2).
  // shifted_pair() then divides that scale by the public leading
  // coefficient.
  const auto &primes = ctx.first_context_data()->parms().coeff_modulus();
  const size_t nprimes = primes.size();
  const double log_centered_scale =
      (log2(S / 4) + log2(coeff[10]) +
       4 * log2(double(primes[nprimes - 1].value())) +
       2 * log2(double(primes[nprimes - 2].value())) +
       log2(double(primes[nprimes - 3].value()))) /
      8;
  double input_scale = exp2(log_centered_scale) / 4;
  V in(4 * nt);
#pragma omp parallel for schedule(static)
  for (int k = 0; k < nt * 4; k++) {
    size_t start = k / 4 * slots, n = min(rows - start, slots);
    D vals(n);
    for (size_t i = 0; i < n; i++)
      vals[i] = input[(start + i) * 4 + k % 4];
    Plaintext u;
    auto pool = MemoryPoolHandle::ThreadLocal();
    codec.encode(vals, input_scale, u, pool);
    encrypt.encrypt(u, in[k], pool);
  }
  double t2 = now();
  auto decode = [&](const V &v) {
    D out(4 * rows);
#pragma omp parallel for schedule(static)
    for (int k = 0; k < nt * 4; k++) {
      size_t start = k / 4 * slots, n = min(rows - start, slots);
      Plaintext u;
      decrypt.decrypt(v[k], u);
      D all;
      codec.decode(u, all, MemoryPoolHandle::ThreadLocal());
      for (size_t i = 0; i < n; i++)
        out[(start + i) * 4 + k % 4] = all[i];
    }
    return out;
  };
  auto first = worker.run(in, coeff, !norm_first);
  double t3 = now();
  int first_count=worker.switches;
  auto second = worker.run(in, coeff, norm_first);
  double t4 = now();
  auto &soft = norm_first ? second : first;
  auto &layer = norm_first ? first : second;
  auto sm = decode(soft);
  auto ln = decode(layer);
  double t5 = now();
  // The first pair of evaluations warmed the public worker.
  ofstream logtimes(dir+"steady");
  logtimes << setprecision(17);
  for(int cycle=0;cycle<6;cycle++) {
    bool reversed=norm_first ^ (cycle%2!=0);
    double begin=now();
    V a=worker.run(in,coeff,!reversed);
    double split=now();
    V b=worker.run(in,coeff,reversed);
    double end=now();
    auto y=decode(reversed?b:a);
    auto z=decode(reversed?a:b);
    for(size_t i=0;i<y.size();++i){
      check(abs(y[i]-sm[i])<=1e-12 && abs(z[i]-ln[i])<=1e-12);
    }
    logtimes<<cycle<<" "<<reversed<<" "<<split-begin<<" "<<end-split<<endl;
  }
  logtimes.close();
  write_vec(dir + "softmax", sm);
  write_vec(dir + "layernorm", ln);
  D times;
  for (int trial = 0; trial <= 5; trial++) {
    double begin = now();
    auto a = worker.affine(in);
    double elapsed = now() - begin;
    auto av = decode(a);
    for (size_t i = 0; i < av.size(); i++)
      check(abs(av[i] - (input[i] * .5 - .125)) <= 1e-6);
    if (trial == 5)
      write_vec(dir + "affine", av);
    if (trial > 0)
      times.push_back(elapsed);
  }
  sort(times.begin(), times.end());
  struct rusage ru{};
  getrusage(RUSAGE_SELF, &ru);
  {
    ofstream k(dir + "public", ios::binary);
    pub.save(k, compr_mode_type::none);
    k.close();
    check(bool(k));
  }
  cout << setprecision(15)
       << "{\"security_profile\":\"SEAL CKKS tc128\",\"degree\":" << degree
       << ",\"variant\":\"spread\"" << ",\"switches\":" << int(worker.switches) << ",\"first_switches\":" << first_count
       << ",\"combined\":" << 1 << ",\"soft_components\":" << soft.at(0).size()
       << ",\"norm_components\":" << layer.at(0).size() << ",\"scale_bits\":" << bits
       << ",\"depth\":" << depth
       << ",\"input_scale\":" << input_scale << ",\"soft_bytes\":"
       << soft.size() * soft.at(0).save_size(compr_mode_type::none)
       << ",\"norm_bytes\":"
       << layer.size() * layer.at(0).save_size(compr_mode_type::none)
       << ",\"max_threads\":" << omp_get_max_threads()
       << ",\"stage1_s\":" << t3 - t2 << ",\"stage2_s\":" << t4 - t3
       << ",\"norm_first\":" << int(norm_first) << ",\"setup_s\":" << t1 - t0
       << ",\"encrypt_s\":" << t2 - t1
       << ",\"softmax_s\":" << (norm_first ? t4 - t3 : t3 - t2)
       << ",\"layernorm_s\":" << (norm_first ? t3 - t2 : t4 - t3)
       << ",\"decode_s\":" << t5 - t4 << ",\"total_s\":" << t5 - t0
       << ",\"affine_s\":" << times[2] << ",\"peak_kib\":" << ru.ru_maxrss
       << ",\"softmax_primes_remaining\":" << soft[0].coeff_modulus_size()
       << ",\"layernorm_primes_remaining\":" << layer[0].coeff_modulus_size()
       << ",\"team\":[";
  for (size_t i = 0; i < team.size(); i++)
    cout << (i ? "," : "") << team[i];
  cout << "]}" << endl;
  return 0;
} catch (const exception &e) {
  cerr << e.what() << endl;
  return 1;
}
