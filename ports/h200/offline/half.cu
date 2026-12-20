
using int32_t=int;using uint32_t=unsigned;using uint64_t=unsigned long long;
using int64_t=long long;using int128_t=__int128;using uint128_t=unsigned __int128;
__constant__ int __cm_log_degree;
#define cm_log_degree() (__cm_log_degree)
namespace std {
template<class A,class B> constexpr bool is_same_v=false;
template<class A> constexpr bool is_same_v<A,A> =true;
}
namespace cheddar {
template<class A> struct make_signed;
template<> struct make_signed<uint32_t>{using type=int32_t;};
template<> struct make_signed<uint64_t>{using type=int64_t;};
template<class A> using make_signed_t=typename make_signed<A>::type;
template<class A> struct dword;
template<> struct dword<uint32_t>{using type=uint64_t;using stype=int64_t;};
template<> struct dword<int32_t>{using type=int64_t;using stype=int64_t;};
template<> struct dword<uint64_t>{using type=uint128_t;using stype=int128_t;};
template<> struct dword<int64_t>{using type=int128_t;using stype=int128_t;};
template<class A> using make_double_word_t=typename dword<A>::type;
template<class A> using make_signed_double_word_t=typename dword<A>::stype;
}


namespace cheddar {
namespace basic {
namespace detail {

template <class... T>
constexpr bool always_false = false;

/**
 * @brief Wide multiplication.
 *
 * @tparam T                             uint32_t, int32_t, uint64_t, or int64_t
 * @param a                              any number
 * @param b                              any number
 * @return make_signed_double_word_t<T>  a * b
 */
template <typename T>
__inline__ __device__ make_double_word_t<T> __mult_wide(const T a, const T b) {
  static_assert(always_false<T>, "Must use correct template specialization");
  return 1;
}

template <>
__inline__ __device__ uint64_t __mult_wide<uint32_t>(const uint32_t a,
                                                     const uint32_t b) {
  uint64_t mult;
  asm("mul.wide.u32 %0, %1, %2;" : "=l"(mult) : "r"(a), "r"(b));
  return mult;
}

template <>
__inline__ __device__ int64_t __mult_wide<int32_t>(const int32_t a,
                                                   const int32_t b) {
  int64_t mult;
  asm("mul.wide.s32 %0, %1, %2;" : "=l"(mult) : "r"(a), "r"(b));
  return mult;
}

template <>
__inline__ __device__ uint128_t __mult_wide<uint64_t>(const uint64_t a,
                                                      const uint64_t b) {
  // TODO(jongmin.kim): better implement this part using 32-bit PTX
  uint64_t hi = __umul64hi(a, b);
  uint64_t lo = a * b;
  return (static_cast<uint128_t>(hi) << 64) | lo;
}

template <>
__inline__ __device__ int128_t __mult_wide<int64_t>(const int64_t a,
                                                    const int64_t b) {
  // TODO (jongmin.kim): better implement this part using 32-bit PTX
  int64_t hi = __mul64hi(a, b);
  uint64_t lo = a * b;
  return (static_cast<int128_t>(hi) << 64) | lo;
}

/**
 * @brief This Montgomery reduction implementation uses signed computation
 * to cover various ranged numbers. Returns signed numbers in (-q, q).
 * Example given in 2^32 word size.
 *
 * @tparam word                 either uint32_t or uint64_t
 * @param a                     any signed number in range [-q*2^31, q*2^31 - 1]
 * @param q                     an odd prime smaller than 2^31
 * @param q_inv                 q^-1 mod 2^32
 * @return make_signed_t<word>  output is in range [-(q-1), q-1]
 */
template <typename word>
__inline__ __device__ make_signed_t<word> __montgomery_reduction_lazy(
    const make_signed_double_word_t<word> a, const word q,
    const make_signed_t<word> q_inv) {
  static_assert(always_false<word>, "Must use correct template specialization");
  return 1;
}

template <>
__inline__ __device__ int32_t __montgomery_reduction_lazy<uint32_t>(
    const int64_t a, const uint32_t q, const int32_t q_inv) {
  int32_t lo, hi;
  asm("mov.b64 {%0, %1}, %2;" : "=r"(lo), "=r"(hi) : "l"(a));
  int32_t temp = lo * q_inv;
  temp = __mulhi(temp, static_cast<int32_t>(q));
  return hi - temp;
}

template <>
__inline__ __device__ int64_t __montgomery_reduction_lazy<uint64_t>(
    const int128_t a, const uint64_t q, const int64_t q_inv) {
  // TODO: better implement this part
  int64_t lo = static_cast<int64_t>(a);
  int64_t hi = static_cast<int64_t>(a >> 64);
  int64_t temp = lo * q_inv;
  temp = __mul64hi(temp, static_cast<int64_t>(q));
  return hi - temp;
}

/**
 * @brief Performs lazy Montgomery modular reduction (a * b) % q and returns
 * result in (-q, q). Example given in 2^32 word size.
 * a * b must be in range [-q*2^31, q*2^31 - 1].
 *
 * @tparam word                 either uint32_t or uint64_t
 * @param a                     any signed number
 * @param b                     any signed number
 * @param q                     an odd prime smaller than 2^31
 * @return make_signed_t<word>  output in range [-(q-1), q-1]
 */
template <typename word>
__inline__ __device__ make_signed_t<word> __mult_montgomery_lazy(
    const make_signed_t<word> a, const make_signed_t<word> b, const word q,
    const make_signed_t<word> q_inv) {
  static_assert(always_false<word>, "Must use correct template specialization");
  return 1;
}

template <>
__inline__ __device__ int32_t __mult_montgomery_lazy<uint32_t>(
    const int32_t a, const int32_t b, const uint32_t q, const int32_t q_inv) {
  int64_t mult = __mult_wide<int32_t>(a, b);
  return __montgomery_reduction_lazy<uint32_t>(mult, q, q_inv);
}

template <>
__inline__ __device__ int64_t __mult_montgomery_lazy<uint64_t>(
    const int64_t a, const int64_t b, const uint64_t q, const int64_t q_inv) {
  // TODO (jongmin.kim): better implement this part
  // hopefully, compiler can do the job for you
  int64_t hi = __mul64hi(a, b);
  int64_t lo = a * b;
  int64_t temp = lo * q_inv;
  temp = __mul64hi(temp, static_cast<int64_t>(q));
  return hi - temp;
}

}  // namespace detail

// Map [-q, q) to [0, q). Keep the correction predicated on newer GPUs:
// the ordinary C++ expression can become a sign mask and unconditional add.
template <typename word>
__inline__ __host__ __device__ void AddIfNegative(make_signed_t<word>& value,
                                                const word q) {
#if defined(__CUDA_ARCH__) && __CUDA_ARCH__ >= 900
  if constexpr (std::is_same_v<word, uint32_t>) {
    const unsigned u = static_cast<unsigned>(value);
    value = static_cast<int32_t>(__viaddmin_u32(u, q, u));
    return;
  }
#endif
#if defined(__CUDA_ARCH__) && __CUDA_ARCH__ > 900
  if constexpr (std::is_same_v<word, uint32_t>) {
    asm("{ .reg .pred p;\n\t"
        "  setp.lt.s32 p, %0, 0;\n\t"
        "  @p add.s32 %0, %0, %1;\n\t"
        "}"
        : "+r"(value)
        : "r"(q));
    return;
  }
#endif
  if (value < 0) value += q;
}

/**
 * @brief Returns Montgomery reduced number in [0, q)
 *
 * @tparam word  either uint32_t or uint64_t
 * @param a      any signed number in range [-q*2^31, q*2^31 - 1]
 * @param q      an odd prime smaller than 2^31
 * @param q_inv  q^-1 mod 2^32
 * @return word  output is in range [0, q-1]
 */
template <typename word>
__inline__ __device__ word
ReduceMontgomery(const make_signed_double_word_t<word> a, const word q,
                 const make_signed_t<word> q_inv) {
  auto res = detail::__montgomery_reduction_lazy<word>(a, q, q_inv);
  AddIfNegative<word>(res, q);
  return static_cast<word>(res);
}

/**
 * @brief Calculates (a + b) % q
 *
 * @tparam word  either uint32_t or uint64_t
 * @param a      any number in range [0, q-1]
 * @param b      any number in range [0, q-1]
 * @param q      an odd prime smaller than 2^31
 * @return word  output in range [0, q-1]
 */
template <typename word>
__inline__ __host__ __device__ word Add(const word a, const word b,
                                        const word q) {
  word res = a + b;
#if defined(__CUDA_ARCH__) && __CUDA_ARCH__ >= 900
  if constexpr (std::is_same_v<word, uint32_t>) {
    // Unsigned decrement wraps iff res < q.
    return __viaddmin_u32(res, 0u - q, res);
  }
#endif
  if (res >= q) res -= q;
  return res;
}

/**
 * @brief Calculates (a - b) % q
 *
 * @tparam word      either uint32_t or uint64_t
 * @param a          any number in range [0, q-1]
 * @param b          any number in range [0, q-1]
 * @param q          an odd prime smaller than 2^31
 * @return uint32_t  output in range [0, q-1]
 */
template <typename word>
__inline__ __host__ __device__ word Sub(const word a, const word b,
                                        const word q) {
  using signed_word = make_signed_t<word>;
  signed_word res = static_cast<signed_word>(a) - static_cast<signed_word>(b);
  AddIfNegative<word>(res, q);
  return static_cast<word>(res);
}

/**
 * @brief Calculates (b - a) % q
 *
 * @tparam word      either uint32_t or uint64_t
 * @param a          any number in range [0, q-1]
 * @param b          any number in range [0, q-1]
 * @param q          an odd prime smaller than 2^31
 * @return uint32_t  output in range [0, q-1]
 */
template <typename word>
__inline__ __host__ __device__ word SubOpposite(const word a, const word b,
                                                const word q) {
  return Sub<word>(b, a, q);
}

/**
 * @brief Calculates (-a) % q
 *
 * @tparam word  either uint32_t or uint64_t
 * @param a      any number in range [0, q-1]
 * @param q      an odd prime smaller than 2^31
 * @return word  output in range [0, q-1]
 */
template <typename word>
__inline__ __host__ __device__ word Negate(const word a, const word q) {
  word res = 0;
  if (a > 0) res = q - a;
  return res;
}

/**
 * @brief Calculates a % q in range [-(q-1)/2, (q-1)/2]
 *
 * @tparam word                 either uint32_t or uint64_t
 * @param a                     any number in range [0, q-1]
 * @param q                     an odd prime smaller than 2^31
 * @return make_signed_t<word>  signed output in range [-(q-1)/2, (q-1)/2]
 */
template <typename word>
__inline__ __host__ __device__ make_signed_t<word> Normalize(const word a,
                                                             const word q) {
  using signed_word = make_signed_t<word>;
  signed_word res = static_cast<signed_word>(a);
  if (a > (q >> 1)) res -= static_cast<signed_word>(q);
  return res;
}

/**
 * @brief Performs lazy Montgomery modular reduction (a * b) % q and returns
 * result in [0, q)
 *
 * @tparam word  either uint32_t or uint64_t
 * @param a      any number in range [0, q-1]
 * @param b      any number in range [0, q-1]
 * @param q      an odd prime smaller than 2^31
 * @return word  output in range [0, q-1]
 */
template <typename word>
__inline__ __device__ word MultMontgomery(const word a, const word b,
                                          const word q,
                                          const make_signed_t<word> q_inv) {
  using signed_word = make_signed_t<word>;
  signed_word res = detail::__mult_montgomery_lazy<word>(
      static_cast<signed_word>(a), static_cast<signed_word>(b), q, q_inv);
  AddIfNegative<word>(res, q);
  return static_cast<word>(res);
}

/**
 * @brief Perform bit reverse of index i
 *
 * @param i              index
 * @param bits           number of bits, should be in range [1, 32]
 * @return unsigned int  bit reversed index
 */
__device__ __inline__ unsigned int BitReverse(const unsigned int i,
                                              const unsigned int bits) {
  return (__brev(i) >> (32 - bits));
}

template <typename word>
__device__ __inline__ word StreamingLoad(const word *src) {
  static_assert("Must use correct template specialization");
  return 0;
}

template <>
__device__ __inline__ uint64_t StreamingLoad(const uint64_t *src) {
  uint64_t dst;
  asm("ld.global.cs.u64 %0, [%1];" : "=l"(dst) : "l"(src));
  return dst;
}

template <>
__device__ __inline__ uint32_t StreamingLoad(const uint32_t *src) {
  uint32_t dst;
  asm("ld.global.cs.u32 %0, [%1];" : "=r"(dst) : "l"(src));
  return dst;
}

template <>
__device__ __inline__ int64_t StreamingLoad(const int64_t *src) {
  int64_t dst;
  asm("ld.global.cs.s64 %0, [%1];" : "=l"(dst) : "l"(src));
  return dst;
}

template <>
__device__ __inline__ int32_t StreamingLoad(const int32_t *src) {
  int32_t dst;
  asm("ld.global.cs.s32 %0, [%1];" : "=r"(dst) : "l"(src));
  return dst;
}

template <typename word>
__device__ __inline__ word StreamingLoadConst(const word *src) {
  static_assert("Must use correct template specialization");
  return 0;
}

template <>
__device__ __inline__ uint64_t StreamingLoadConst(const uint64_t *src) {
  uint64_t dst;
  asm("ldu.global.u64 %0, [%1];" : "=l"(dst) : "l"(src));
  return dst;
}

template <>
__device__ __inline__ uint32_t StreamingLoadConst(const uint32_t *src) {
  uint32_t dst;
  asm("ldu.global.u32 %0, [%1];" : "=r"(dst) : "l"(src));
  return dst;
}

template <>
__device__ __inline__ int64_t StreamingLoadConst(const int64_t *src) {
  int64_t dst;
  asm("ldu.global.s64 %0, [%1];" : "=l"(dst) : "l"(src));
  return dst;
}

template <>
__device__ __inline__ int32_t StreamingLoadConst(const int32_t *src) {
  int32_t dst;
  asm("ldu.global.s32 %0, [%1];" : "=r"(dst) : "l"(src));
  return dst;
}

template <typename word, int size>
__device__ __inline__ void VectorizedMove(word *dst, const word *src) {
  constexpr int Byte = sizeof(word) * size;
  constexpr int LoopNum = Byte / 16;
  if constexpr (Byte >= 16) {
    const int4 *src4 = reinterpret_cast<const int4 *>(src);
    int4 *dst4 = reinterpret_cast<int4 *>(dst);
#pragma unroll
    for (int i = 0; i < LoopNum; i++) {
      dst4[i] = src4[i];
    }
  } else if constexpr (Byte == 8) {
    const int2 *src2 = reinterpret_cast<const int2 *>(src);
    int2 *dst2 = reinterpret_cast<int2 *>(dst);
    dst2[0] = src2[0];
  } else if constexpr (Byte == 4) {
    dst[0] = src[0];
  }
}

}  // namespace basic
}  // namespace cheddar



namespace cheddar {
namespace kernel {

struct BConvConfig {
  static constexpr int kUnrollNumber = 4;
  static constexpr int kLimbBatching = 3;
  static constexpr int kNumThreadsX = 64;
  static constexpr int kNumThreadsY = 4;
  static constexpr int kMaxNumAccum = 4;
  static_assert(kMaxNumAccum % kNumThreadsY == 0);
};

__device__ __inline__ void CenterBConvAccumulator(int64_t& value, uint32_t q) {
  // For |value| < 3/2 * period, map into [-period/2, period/2).
  const int64_t period = static_cast<int64_t>(q) << 32;
  if (value < 0) value += period;
  if (value >= (period >> 1)) value -= period;
}

template<int X, int Batch> struct VR5Tile : BConvConfig {
  static constexpr int kNumThreadsX = X;
  static constexpr int kLimbBatching = Batch;
};

template <typename word, bool reduce_intermediate, typename C>
__global__ void ModSwitchMatrixMult(word *dst, const word *primes,
                                    const make_signed_t<word> *inv_primes,
                                    const int src_len, const int dst_len,
                                    const int skip_start, const int skip_end,
                                    const make_signed_t<word> *src,
                                    const make_signed_t<word> *bconv_table) {

  // Load bconv_table into shared memory
  using signed_word = make_signed_t<word>;
  using signed_d_word = make_signed_double_word_t<word>;

  extern __shared__ char __smem[];
  int log_degree = cm_log_degree();

  // Both input residues and the double-Montgomery table are centered.
  // Setup proves a table-wide bound before selecting the no-reduction path.
  signed_word *bconv_vector = reinterpret_cast<signed_word *>(__smem);
  int bconv_vector_size = src_len * (C::kLimbBatching * C::kNumThreadsY);

  signed_word *poly_frag = bconv_vector + bconv_vector_size;

  // Loading bconv table into shared memory
  int thread_idx_flattened = threadIdx.x + threadIdx.y * C::kNumThreadsX;
  int block_offset = blockIdx.y * bconv_vector_size;
  int bconv_table_size = src_len * dst_len;
  for (int i = thread_idx_flattened; i < bconv_vector_size;
       i += (C::kNumThreadsX * C::kNumThreadsY)) {
    int bconv_table_index = i + block_offset;
    if (bconv_table_index < bconv_table_size) {
      bconv_vector[i] = bconv_table[bconv_table_index];
    }
  }
  // __syncthreads();

  // Precomputation of offset for src & bconv_vector
  int degree_index =
      blockIdx.x * (C::kNumThreadsX * C::kUnrollNumber) + threadIdx.x * C::kUnrollNumber;
  src += degree_index;
  bconv_vector += src_len * threadIdx.y * C::kLimbBatching;
  poly_frag += threadIdx.x * C::kUnrollNumber;

  // Actual accumulation
  // Each thread is in charge of computing C::kLimbBatching x C::kUnrollNumber
  // submatrix of dst
  signed_d_word accum[C::kLimbBatching][C::kUnrollNumber] = {0};
  signed_word reg_poly[C::kUnrollNumber];
  int dst_y_position =
      blockIdx.y * (C::kLimbBatching * C::kNumThreadsY) + threadIdx.y * C::kLimbBatching;

  word reg_primes[C::kLimbBatching];
  signed_word reg_inv_primes[C::kLimbBatching];
  for (int i = 0; i < C::kLimbBatching; i++) {
    int prime_index = dst_y_position + i;
    if (prime_index >= dst_len) break;

    if (prime_index >= skip_start) {
      prime_index += (skip_end - skip_start);
    }
    reg_primes[i] = basic::StreamingLoadConst(primes + prime_index);
    reg_inv_primes[i] = basic::StreamingLoadConst(inv_primes + prime_index);
  }

  for (int i = 0; i < src_len; i += C::kMaxNumAccum) {
    // 1. Load (C::kNumThreadsX * C::kUnrollNumber) x C::kMaxNumAccum chunk from memory
    // and store it in shared memory (poly_frag)
    if (i > 0)
      __syncthreads();  // works like a lock_acquire (we don't need to lock
                        // until reading __smem)
#pragma unroll
    for (int j = 0; j < (C::kMaxNumAccum / C::kNumThreadsY); j++) {
      int y_pos = j * C::kNumThreadsY + threadIdx.y;
      if (i + y_pos >= src_len) break;
      basic::VectorizedMove<signed_word, C::kUnrollNumber>(
          poly_frag + y_pos * (C::kNumThreadsX * C::kUnrollNumber),
          src + (y_pos << log_degree));
    }
    __syncthreads();  // works like a lock_release

    // 2. Perform actual matrix multiplication
    for (int j = 0; j < C::kMaxNumAccum; j++) {
      if (i + j >= src_len) break;

      basic::VectorizedMove<signed_word, C::kUnrollNumber>(
          reg_poly, poly_frag + j * (C::kUnrollNumber * C::kNumThreadsX));
      for (int k = 0; k < C::kLimbBatching; k++) {
        if (dst_y_position + k >= dst_len) break;  // out of bounds
        signed_word bconv_const = bconv_vector[src_len * k];
#pragma unroll
        for (int l = 0; l < C::kUnrollNumber; l++) {
          accum[k][l] += basic::detail::__mult_wide(reg_poly[l], bconv_const);
        }
      }
      // BConv vector offset: i * C::kMaxNumAccum + j
      bconv_vector += 1;
    }

    // The fallback recenters every tile, including a partial final tile.
    if constexpr (std::is_same_v<word, uint32_t> && reduce_intermediate) {
      for (int k = 0; k < C::kLimbBatching; k++) {
        if (dst_y_position + k >= dst_len) break;
#pragma unroll
        for (int l = 0; l < C::kUnrollNumber; l++) {
          CenterBConvAccumulator(accum[k][l], reg_primes[k]);
        }
      }
    }

    // src offset: i * C::kMaxNumAccum * degree
    src += (C::kMaxNumAccum << log_degree);
  }

  for (int k = 0; k < C::kLimbBatching; k++) {
    int prime_index = dst_y_position + k;
    if (dst_y_position + k >= dst_len) break;  // out of bound
    if (prime_index >= skip_start) {
      prime_index += (skip_end - skip_start);
    }
    word prime = reg_primes[k];
    signed_word inv_prime = reg_inv_primes[k];
    word res_tmp[C::kUnrollNumber];
#pragma unroll
    for (int l = 0; l < C::kUnrollNumber; l++) {
      if constexpr (std::is_same_v<word, uint32_t> && !reduce_intermediate) {
        // |accum| < 3/2 * q * 2^32 by the setup check. One final correction
        // establishes the existing Montgomery input range [-q*2^31, q*2^31).
        CenterBConvAccumulator(accum[k][l], prime);
      }
      res_tmp[l] = basic::ReduceMontgomery(accum[k][l], prime, inv_prime);
    }
    basic::VectorizedMove<word, C::kUnrollNumber>(
        dst + (prime_index << log_degree) + degree_index, res_tmp);
  }
}


}}



namespace cheddar {
namespace kernel {

// Bounded by-value descriptors avoid temporary GPU pointer tables and copies.
constexpr int kFusedMaxGS = 8;
constexpr int kFusedMaxBS = 8;
constexpr int kBSGSMaxBS = 32;
constexpr int kBSGSMaxPlaintexts = 128;
constexpr int kFusedMaxKM = 4;
constexpr int kSplitMaxKM = 16;
constexpr int kHoistBlockSize = 256;

template <typename word>
struct BSPointers {
  const word *modup[kSplitMaxKM]{};
  const word *key_b[kFusedMaxBS][kSplitMaxKM]{};
  const word *key_a[kFusedMaxBS][kSplitMaxKM]{};
  word *dst_b[kFusedMaxBS]{};
  word *dst_a[kFusedMaxBS]{};
  int key_extra[kFusedMaxBS]{};
  uint32_t galois[kFusedMaxBS]{};
};

template <typename word>
struct GSPointers {
  int log_stride = 0;
  const word *baby_b[kFusedMaxBS]{};
  const word *baby_a[kFusedMaxBS]{};
  const word *plaintext[kFusedMaxGS][kFusedMaxBS]{};
  word *dst_b[kFusedMaxGS]{};
  word *dst_a[kFusedMaxGS]{};
};

template <typename word>
struct BSGSPointers {
  int log_stride = 0;
  const word *modup[kFusedMaxKM]{};
  const word *key_b[kBSGSMaxBS * kFusedMaxKM]{};
  const word *key_a[kBSGSMaxBS * kFusedMaxKM]{};
  const word *plaintext[kBSGSMaxPlaintexts]{};
  word *dst_b[kFusedMaxGS]{};
  word *dst_a[kFusedMaxGS]{};
  int key_extra[kBSGSMaxBS]{};
  uint32_t galois[kBSGSMaxBS]{};
};

// Descriptors must also fit the 4KiB kernel-argument limit of older
// supported GPUs.
static_assert(sizeof(BSPointers<uint64_t>) + 128 < 4096);
static_assert(sizeof(GSPointers<uint64_t>) + 128 < 4096);
static_assert(sizeof(BSGSPointers<uint64_t>) + 128 < 4096);

// Adjacent lane groups represent the same coefficients and different GS tiles.
// For fused key switching, group zero produces each BS result once and shuffles
// distribute it. Per-thread state is bounded by the GS tile, independent of BS.
struct HoistWarpTile {
  int index;
  int group;
  int source_lane;

  __device__ explicit HoistWarpTile(int log_lanes) {
    const int mask = (1 << log_lanes) - 1;
    const int global_thread = blockIdx.x * blockDim.x + threadIdx.x;
    source_lane = threadIdx.x & mask;
    index = ((global_thread >> 5) << log_lanes) + source_lane;
    group = (threadIdx.x & 31) >> log_lanes;
  }

  template <typename word>
  __device__ word Broadcast(word value) const {
    if constexpr (sizeof(word) == 8) {
      return static_cast<word>(__shfl_sync(
          0xffffffffu, static_cast<unsigned long long>(value), source_lane));
    } else {
      return __shfl_sync(0xffffffffu, value, source_lane);
    }
  }
};

template <typename word>
__global__ void BSFusedKernel(
    const BSPointers<word> ptrs, int num_digits, int num_rotations,
    const word *primes, const make_signed_t<word> *inv_primes, int num_q,
    const word *pseudo_b) {
  const int i = blockIdx.x * blockDim.x + threadIdx.x;
  const int log_degree = cm_log_degree();
  const int prime_index = i >> log_degree;
  const int limb_offset = prime_index << log_degree;
  const uint32_t reversed =
      basic::BitReverse(i - limb_offset, log_degree + 1) + 1;
  const word prime = basic::StreamingLoadConst(primes + prime_index);
  const auto montgomery = basic::StreamingLoadConst(inv_primes + prime_index);
  const word b = prime_index < num_q ? pseudo_b[i] : 0;
  for (int r = 0; r < num_rotations; ++r) {
    const int dst = limb_offset + basic::BitReverse(
        reversed * ptrs.galois[r] - 1, log_degree + 1);
    const int key_index = i + (prime_index >= num_q ? ptrs.key_extra[r] : 0);
    word result_b = 0;
    word result_a = 0;
    for (int k = 0; k < num_digits; ++k) {
      // Cache the ModUp input reused by the other rotations in this batch.
      const word a = ptrs.modup[k][i];
      const word kb = basic::StreamingLoad(ptrs.key_b[r][k] + key_index);
      const word ka = basic::StreamingLoad(ptrs.key_a[r][k] + key_index);
      result_b = basic::Add(result_b,
          basic::MultMontgomery(a, kb, prime, montgomery), prime);
      result_a = basic::Add(result_a,
          basic::MultMontgomery(a, ka, prime, montgomery), prime);
    }
    ptrs.dst_b[r][dst] = basic::Add(result_b, b, prime);
    ptrs.dst_a[r][dst] = result_a;
  }
}

template <typename word>
__device__ word LoadHoistPlaintext(const word *src, int index, int log_stride) {
  // Packed values are reused by neighboring coefficients; preserve them in L1.
  if (log_stride != 0) return src[index >> log_stride];
  return basic::StreamingLoad(src + index);
}

template <typename word, int GSPerLane, bool Direct = false>
__global__ void GSFusedKernel(
    const GSPointers<word> ptrs, int num_bs, int num_gs, bool accumulate,
    const word *primes, const make_signed_t<word> *inv_primes, int log_lanes) {
  const HoistWarpTile tile(Direct ? 5 : log_lanes);
  const int i = tile.index;
  const int prime_index = i >> cm_log_degree();
  const word prime = basic::StreamingLoadConst(primes + prime_index);
  const auto montgomery = basic::StreamingLoadConst(inv_primes + prime_index);
  word sums_b[GSPerLane]{};
  word sums_a[GSPerLane]{};
  for (int b = 0; b < num_bs; ++b) {
    word baby_b = 0;
    word baby_a = 0;
    // These inputs are already materialized. Repeated lane addresses are
    // coalesced by the load path; no producer branch or shuffle is needed.
    if (ptrs.baby_b[b] != nullptr) {
      baby_b = ptrs.baby_b[b][i];
      baby_a = ptrs.baby_a[b][i];
    }
#pragma unroll
    for (int g = 0; g < GSPerLane; ++g) {
      const int giant = tile.group * GSPerLane + g;
      if (giant >= num_gs) continue;
      const word *pt = ptrs.plaintext[giant][b];
      if (pt == nullptr) continue;
      const word m = LoadHoistPlaintext(pt, i, ptrs.log_stride);
      sums_b[g] = basic::Add(sums_b[g],
          basic::MultMontgomery(baby_b, m, prime, montgomery), prime);
      sums_a[g] = basic::Add(sums_a[g],
          basic::MultMontgomery(baby_a, m, prime, montgomery), prime);
    }
  }
#pragma unroll
  for (int g = 0; g < GSPerLane; ++g) {
    const int giant = tile.group * GSPerLane + g;
    if (giant >= num_gs) continue;
    if (accumulate) {
      sums_b[g] = basic::Add(sums_b[g], ptrs.dst_b[giant][i], prime);
      sums_a[g] = basic::Add(sums_a[g], ptrs.dst_a[giant][i], prime);
    }
    ptrs.dst_b[giant][i] = sums_b[g];
    ptrs.dst_a[giant][i] = sums_a[g];
  }
}

// Stream one BS result directly into a fixed-size GS accumulator tile.
// The only template dimension is a hardware tile (2 or 4), not the transform's
// BS/GS/KM sizes. All lanes participate in broadcasts, including a partial tile.
template <typename word, int GSPerLane, bool Direct = false>
__global__ void BSGSFusedKernel(
    const BSGSPointers<word> ptrs, int num_bs, int num_gs, int num_digits,
    const word *primes, const make_signed_t<word> *inv_primes, int num_q,
    const word *pseudo_b, const word *zero_a, int log_lanes) {
  const HoistWarpTile tile(Direct ? 5 : log_lanes);
  const int i = tile.index;
  word sums_b[GSPerLane]{};
  word sums_a[GSPerLane]{};
  const int log_degree = cm_log_degree();
  const int prime_index = i >> log_degree;
  const int limb_offset = prime_index << log_degree;
  const uint32_t reversed =
      basic::BitReverse(i - limb_offset, log_degree + 1) + 1;
  const word prime = basic::StreamingLoadConst(primes + prime_index);
  const auto montgomery = basic::StreamingLoadConst(inv_primes + prime_index);

  for (int b = 0; b < num_bs; ++b) {
    word result_b = 0;
    word result_a = 0;
    if (tile.group == 0) {
      if (ptrs.key_a[b * kFusedMaxKM] == nullptr) {
        result_b = pseudo_b[i];
        result_a = zero_a[i];
      } else {
        const int src = limb_offset + basic::BitReverse(
            reversed * ptrs.galois[b] - 1, log_degree + 1);
        const int key_index =
            src + (prime_index >= num_q ? ptrs.key_extra[b] : 0);
        for (int k = 0; k < num_digits; ++k) {
          // ModUp is reused across rotations. Streaming/evict-first loads here
          // discard useful data while the one-use key/plaintext streams advance.
          const word a = ptrs.modup[k][src];
          const int key = b * kFusedMaxKM + k;
          const word kb = basic::StreamingLoad(ptrs.key_b[key] + key_index);
          const word ka = basic::StreamingLoad(ptrs.key_a[key] + key_index);
          result_b = basic::Add(result_b,
              basic::MultMontgomery(a, kb, prime, montgomery), prime);
          result_a = basic::Add(result_a,
              basic::MultMontgomery(a, ka, prime, montgomery), prime);
        }
        if (prime_index < num_q) {
          result_b = basic::Add(result_b, pseudo_b[src], prime);
        }
      }
    }
    if constexpr (!Direct) {
      result_b = tile.Broadcast(result_b);
      result_a = tile.Broadcast(result_a);
    }
#pragma unroll
    for (int g = 0; g < GSPerLane; ++g) {
      const int giant = tile.group * GSPerLane + g;
      if (giant >= num_gs) continue;
      const word *pt = ptrs.plaintext[b * num_gs + giant];
      if (pt == nullptr) continue;
      const word m = LoadHoistPlaintext(pt, i, ptrs.log_stride);
      sums_b[g] = basic::Add(sums_b[g],
          basic::MultMontgomery(result_b, m, prime, montgomery), prime);
      sums_a[g] = basic::Add(sums_a[g],
          basic::MultMontgomery(result_a, m, prime, montgomery), prime);
    }
  }
#pragma unroll
  for (int g = 0; g < GSPerLane; ++g) {
    const int giant = tile.group * GSPerLane + g;
    if (giant >= num_gs) continue;
    ptrs.dst_b[giant][i] = sums_b[g];
    ptrs.dst_a[giant][i] = sums_a[g];
  }
}


template __global__ void BSGSFusedKernel<uint32_t,2,true>(const BSGSPointers<uint32_t>,int,int,int,const uint32_t*,const int32_t*,int,const uint32_t*,const uint32_t*,int);
template __global__ void GSFusedKernel<uint32_t,2,true>(const GSPointers<uint32_t>,int,int,bool,const uint32_t*,const int32_t*,int);

template __global__ void BSGSFusedKernel<uint32_t,2,false>(const BSGSPointers<uint32_t>,int,int,int,const uint32_t*,const int32_t*,int,const uint32_t*,const uint32_t*,int);
template __global__ void GSFusedKernel<uint32_t,2,false>(const GSPointers<uint32_t>,int,int,bool,const uint32_t*,const int32_t*,int);

template __global__ void BSGSFusedKernel<uint32_t,4,true>(const BSGSPointers<uint32_t>,int,int,int,const uint32_t*,const int32_t*,int,const uint32_t*,const uint32_t*,int);
template __global__ void GSFusedKernel<uint32_t,4,true>(const GSPointers<uint32_t>,int,int,bool,const uint32_t*,const int32_t*,int);

template __global__ void BSGSFusedKernel<uint32_t,4,false>(const BSGSPointers<uint32_t>,int,int,int,const uint32_t*,const int32_t*,int,const uint32_t*,const uint32_t*,int);
template __global__ void GSFusedKernel<uint32_t,4,false>(const GSPointers<uint32_t>,int,int,bool,const uint32_t*,const int32_t*,int);

template __global__ void BSGSFusedKernel<uint32_t,8,true>(const BSGSPointers<uint32_t>,int,int,int,const uint32_t*,const int32_t*,int,const uint32_t*,const uint32_t*,int);
template __global__ void GSFusedKernel<uint32_t,8,true>(const GSPointers<uint32_t>,int,int,bool,const uint32_t*,const int32_t*,int);

template __global__ void BSGSFusedKernel<uint32_t,8,false>(const BSGSPointers<uint32_t>,int,int,int,const uint32_t*,const int32_t*,int,const uint32_t*,const uint32_t*,int);
template __global__ void GSFusedKernel<uint32_t,8,false>(const GSPointers<uint32_t>,int,int,bool,const uint32_t*,const int32_t*,int);
template __global__ void ModSwitchMatrixMult<uint32_t,true,VR5Tile<32,2>>(uint32_t*,const uint32_t*,const int32_t*,int,int,int,int,const int32_t*,const int32_t*);
template __global__ void ModSwitchMatrixMult<uint32_t,false,VR5Tile<32,2>>(uint32_t*,const uint32_t*,const int32_t*,int,int,int,int,const int32_t*,const int32_t*);
template __global__ void ModSwitchMatrixMult<uint32_t,true,VR5Tile<32,3>>(uint32_t*,const uint32_t*,const int32_t*,int,int,int,int,const int32_t*,const int32_t*);
template __global__ void ModSwitchMatrixMult<uint32_t,false,VR5Tile<32,3>>(uint32_t*,const uint32_t*,const int32_t*,int,int,int,int,const int32_t*,const int32_t*);
template __global__ void ModSwitchMatrixMult<uint32_t,true,VR5Tile<32,4>>(uint32_t*,const uint32_t*,const int32_t*,int,int,int,int,const int32_t*,const int32_t*);
template __global__ void ModSwitchMatrixMult<uint32_t,false,VR5Tile<32,4>>(uint32_t*,const uint32_t*,const int32_t*,int,int,int,int,const int32_t*,const int32_t*);
template __global__ void ModSwitchMatrixMult<uint32_t,true,VR5Tile<64,2>>(uint32_t*,const uint32_t*,const int32_t*,int,int,int,int,const int32_t*,const int32_t*);
template __global__ void ModSwitchMatrixMult<uint32_t,false,VR5Tile<64,2>>(uint32_t*,const uint32_t*,const int32_t*,int,int,int,int,const int32_t*,const int32_t*);
template __global__ void ModSwitchMatrixMult<uint32_t,true,VR5Tile<64,3>>(uint32_t*,const uint32_t*,const int32_t*,int,int,int,int,const int32_t*,const int32_t*);
template __global__ void ModSwitchMatrixMult<uint32_t,false,VR5Tile<64,3>>(uint32_t*,const uint32_t*,const int32_t*,int,int,int,int,const int32_t*,const int32_t*);
template __global__ void ModSwitchMatrixMult<uint32_t,true,VR5Tile<64,4>>(uint32_t*,const uint32_t*,const int32_t*,int,int,int,int,const int32_t*,const int32_t*);
template __global__ void ModSwitchMatrixMult<uint32_t,false,VR5Tile<64,4>>(uint32_t*,const uint32_t*,const int32_t*,int,int,int,int,const int32_t*,const int32_t*);

}}
