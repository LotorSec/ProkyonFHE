// Row-wise circuits on the same SEAL 4.1.2 parameter sets as selector and nonlinear.
#pragma once

#include <seal/seal.h>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace circuits {
using seal::Ciphertext;
using seal::Plaintext;
using seal::SEALContext;
using Batch = std::vector<Ciphertext>;
using Values = std::vector<double>;

static_assert(SEAL_VERSION_MAJOR == 4 && SEAL_VERSION_MINOR == 1 && SEAL_VERSION_PATCH == 2,
              "Build circuits with the pinned SEAL 4.1.2.");
constexpr std::uint64_t modulus = 65537;
constexpr double scale = double(1ULL << 46);

inline void require(bool ok, const char *message) {
    if (!ok) throw std::runtime_error(message);
}

// Require a complete token of the right type. Parsing an index or field
// element via double would accept some fractions after rounding.
template<class T> T operand(std::istream &in) {
    std::string text;
    require(bool(in >> text), "Missing circuit operand.");
    T value{};
    const char *end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, value);
    require(parsed.ec == std::errc{} && parsed.ptr == end, "Invalid circuit number.");
    return value;
}

struct Instruction {
    char op;
    int left, right, depth;
    double scalar;
};

struct Program {
    bool approximate;
    int rows, width;
    bool needs_relin = false;
    std::vector<Instruction> nodes;
    std::vector<int> outputs;

    explicit Program(const std::string &text) {
        std::istringstream in(text);
        std::string magic, scheme;
        in >> magic >> scheme;
        rows = operand<int>(in);
        width = operand<int>(in);
        const int count = operand<int>(in), results = operand<int>(in);
        const bool extended = magic == "PFC2";
        const int bound = extended ? 128 : 32;
        require((magic == "PFC1" || extended) && (scheme == "ckks" || scheme == "bgv")
                && rows >= 1 && rows <= 32768 && width >= 1 && width <= bound
                && count >= 1 && count <= (extended ? 8192 : 512)
                && results >= 1 && results <= bound,
                "Invalid circuit header.");
        approximate = scheme == "ckks";
        for (int i = 0; i < count; ++i) {
            Instruction n{};
            std::string op;
            require(bool(in >> op) && op.size() == 1, "Invalid circuit operation.");
            n.op = op.front();
            n.left = operand<int>(in);
            const bool real = approximate && (n.op == 'a' || n.op == 'm');
            const double b = real ? operand<double>(in) : operand<int>(in);
            require(std::isfinite(b)
                    && n.left >= 0 && n.left < (n.op == 'i' ? width : i),
                    "Invalid circuit operand.");
            n.depth = n.op == 'i' ? 0 : nodes[n.left].depth;
            switch (n.op) {
            case 'i': case 'n':
                require(b == 0, "Unexpected operand.");
                break;
            case 'a': case 'm':
                require(std::abs(b) <= 1e6 &&
                        (approximate || (std::trunc(b) == b && b >= 0 && b < modulus)),
                        "Invalid public coefficient.");
                n.scalar = b;
                // A chain of public BGV factors is one field element. Apply it
                // once to the original operand, keeping intermediates available
                // if other expressions also refer to them.
                if (!approximate && n.op == 'm' && nodes[n.left].op == 'm') {
                    const auto &previous = nodes[n.left];
                    n.scalar = (std::uint64_t(previous.scalar) * std::uint64_t(b)) % modulus;
                    n.left = previous.left;
                }
                if (approximate && n.op == 'm') ++n.depth;
                break;
            case '+': case '-': case '*':
                require(b >= 0 && b < i && std::trunc(b) == b, "Invalid circuit reference.");
                n.right = static_cast<int>(b);
                n.depth = std::max(n.depth, nodes[n.right].depth) + (n.op == '*');
                // Lower a + (-b) to subtraction, including a + (-a).
                if (n.op == '+' && nodes[n.left].op == 'n') std::swap(n.left, n.right);
                if (n.op == '+' && nodes[n.right].op == 'n') {
                    n.op = '-';
                    n.right = nodes[n.right].left;
                }
                if (n.op == '*' && approximate) needs_relin = true;
                break;
            default:
                throw std::runtime_error("Unknown operation.");
            }
            require(n.depth <= (approximate ? 5 : 1), "Circuit depth exceeded.");
            nodes.push_back(n);
        }
        for (int i = 0; i < results; ++i) {
            const int id = operand<int>(in);
            require(id >= 0 && id < count, "Invalid circuit output.");
            outputs.push_back(id);
        }
        in >> std::ws;
        require(in.eof(), "Trailing circuit instructions.");
        if (extended) check_live_set();
    }

    // Reject a very wide graph before allocating large ciphertext buffers.
    // Count the last consumer of each node, including retained output nodes.
    void check_live_set() const {
        const int count = static_cast<int>(nodes.size());
        std::vector<int> last(count, -1), freed(count + 1);
        for (int i = 0; i < count; ++i) {
            const auto &n = nodes[i];
            if (n.op != 'i') last[n.left] = i;
            if (n.op == '+' || n.op == '-' || n.op == '*') last[n.right] = i;
        }
        for (int id : outputs) last[id] = count;
        int live = 0;
        for (int i = 0; i < count; ++i) {
            if (last[i] >= 0) ++freed[last[i]];
            require(++live <= 512, "More than 512 live ciphertexts.");
            live -= freed[i] + (last[i] < 0);
        }
    }

    SEALContext context() const {
        using namespace seal;
        EncryptionParameters p(approximate ? scheme_type::ckks : scheme_type::bgv);
        if (approximate) {
            p.set_poly_modulus_degree(16384);
            p.set_coeff_modulus(CoeffModulus::Create(16384, {54,50,50,46,46,46,46,46,54}));
        } else {
            p.set_poly_modulus_degree(4096);
            p.set_coeff_modulus(CoeffModulus::BFVDefault(4096, sec_level_type::tc128));
            p.set_plain_modulus(modulus);
        }
        SEALContext ctx(p, true, sec_level_type::tc128);
        require(ctx.parameters_set(), "Invalid SEAL context.");
        return ctx;
    }

    int slots() const { return approximate ? 8192 : 4096; }
};

// Public evaluator. Its inputs contain neither the secret key nor the example rows.
class Engine {
    const Program &program;
    seal::Evaluator eval;
    std::unique_ptr<seal::CKKSEncoder> ckks;
    std::unique_ptr<seal::BatchEncoder> bgv;

    Plaintext constant(const Ciphertext &x, double value) const {
        Plaintext p;
        if (ckks) ckks->encode(value, x.parms_id(), x.scale(), p);
        else bgv->encode(std::vector<std::uint64_t>(bgv->slot_count(), std::uint64_t(value)), p);
        return p;
    }

    // All CKKS values at level d have the same actual scale. A product at
    // scale s leaves s*s/q after rescaling. Move a shallower branch by
    // multiplying by encoded ones, without editing its scale metadata.
    void align(Ciphertext &x, int from, int to) {
        if (!ckks) return;
        for (int i = from; i < to; ++i) {
            eval.multiply_plain_inplace(x, constant(x, 1));
            eval.rescale_to_next_inplace(x);
        }
    }

    // Recognize p*(x+a) +/- q*(x+b) when the x terms cancel exactly.
    // This includes equal branches and opposite weights on constant neurons.
    // Use only the public plan. SEAL's transparency checks stay enabled.
    std::optional<double> public_result(const Instruction &n) const {
        if (n.op == 'm' && n.scalar == 0) return 0;
        if (n.op != '+' && n.op != '-') return std::nullopt;
        const auto &nodes = program.nodes;
        auto split = [&](int id) {
            double weight = 1, bias = 0;
            if (nodes[id].op == 'm') {
                weight = nodes[id].scalar;
                id = nodes[id].left;
            }
            if (nodes[id].op == 'a') {
                bias = nodes[id].scalar;
                id = nodes[id].left;
            }
            // All zero products use the same independently encrypted zero.
            if (nodes[id].op == 'm' && nodes[id].scalar == 0) id = -1;
            return std::make_tuple(id, weight, bias);
        };
        const auto [x, p, a] = split(n.left);
        const auto [y, q, b] = split(n.right);
        const double factor = n.op == '+' ? p + q : p - q;
        if (ckks ? factor != 0 : std::fmod(factor, modulus) != 0) return std::nullopt;
        if (x != y && p != 0) return std::nullopt;
        double result = p * (a - b);
        if (!ckks) {
            result = std::fmod(result, modulus);
            if (result < 0) result += modulus;
        }
        return result;
    }

public:
    Engine(const Program &p, const SEALContext &ctx) : program(p), eval(ctx) {
        if (p.approximate) ckks = std::make_unique<seal::CKKSEncoder>(ctx);
        else bgv = std::make_unique<seal::BatchEncoder>(ctx);
    }

    Plaintext encode(const Values &column) const {
        Plaintext p;
        if (ckks) ckks->encode(column, scale, p);
        else bgv->encode(std::vector<std::uint64_t>(column.begin(), column.end()), p);
        return p;
    }

    Values decode(const Plaintext &p) const {
        Values values;
        if (ckks) ckks->decode(p, values);
        else {
            std::vector<std::uint64_t> integers;
            bgv->decode(p, integers);
            values.assign(integers.begin(), integers.end());
        }
        return values;
    }

    Batch evaluate(const Batch &input, const seal::RelinKeys &keys) {
        const auto &nodes = program.nodes;
        std::vector<unsigned> uses(nodes.size());
        for (const auto &n : nodes) {
            if (n.op != 'i') ++uses[n.left];
            if (n.op == '+' || n.op == '-' || n.op == '*') ++uses[n.right];
        }
        for (int i : program.outputs) ++uses[i];
        Batch values(nodes.size());
        auto release = [&](int i) {
            if (--uses[i] == 0) values[i].release();
        };
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            const auto &n = nodes[i];
            auto &out = values[i];
            if (n.op == 'i') {
                if (uses[i]) out = input.at(n.left);
                continue;
            }
            const bool binary = n.op == '+' || n.op == '-' || n.op == '*';
            if (auto value = public_result(n)) {
                // SEAL rejects transparent products. Use the owner's independently
                // encrypted all-zero column and keep the declared output level.
                out = input.back();
                align(out, 0, n.depth);
                if (*value != 0) eval.add_plain_inplace(out, constant(out, *value));
            } else if (binary) {
                const int level = n.depth - (n.op == '*');
                out = values[n.left];
                align(out, nodes[n.left].depth, level);
                Ciphertext rhs = values[n.right];
                align(rhs, nodes[n.right].depth, level);
                if (n.op == '+') eval.add_inplace(out, rhs);
                if (n.op == '-') eval.sub_inplace(out, rhs);
                if (n.op == '*') {
                    if (n.left == n.right) eval.square_inplace(out);
                    else eval.multiply_inplace(out, rhs);
                    // At BGV depth one we retain the complete three-component product.
                    if (ckks) {
                        eval.relinearize_inplace(out, keys);
                        eval.rescale_to_next_inplace(out);
                    }
                }
            } else {
                out = values[n.left];
                if (n.op == 'n') eval.negate_inplace(out);
                if (n.op == 'a') eval.add_plain_inplace(out, constant(out, n.scalar));
                if (n.op == 'm') {
                    eval.multiply_plain_inplace(out, constant(out, n.scalar));
                    if (ckks) eval.rescale_to_next_inplace(out);
                }
            }
            release(n.left);
            if (binary) release(n.right);
            if (!uses[i]) out.release();
        }
        Batch result;
        for (int i : program.outputs) result.push_back(values[i]);
        return result;
    }
};
} // namespace circuits
