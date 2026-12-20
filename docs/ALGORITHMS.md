# How ProkyonFHE reduces encrypted work

The useful question for a circuit designer is often **which intermediate values can we avoid calculating twice?** A multiplication between ciphertexts creates work downstream, including scale management and sometimes relinearization. Computing fewer independent quantities can help even if the plaintext version of the formula looks longer.

The underlying schemes are BGV and CKKS. The identities below are standard algebra. ProkyonFHE's contribution is the way it combines the identities with a concrete packing layout, evaluation order, memory reuse and checked implementations. We have not established first publication of the identities or a new cryptographic scheme.

## 1. One product selects a value

Let $L$ and $R$ be the two encrypted operands and let $b$ encrypt either zero or one. Start with the usual weighted sum and collect the terms that contain the flag.

$$
bL+(1-b)R=R+b(L-R)
$$

The second expression takes a subtraction, one ciphertext product and an addition. Writing both weighted terms independently would use two products. For $L=7$ and $R=42$, the worker evaluates $42-35b$. It returns an encryption of 7 for a flag of one and 42 for zero.

BGV evaluates this identity in the plaintext ring. The implementation uses modulus 65,537 and validates unsigned 16-bit inputs. One packed request makes 4,096 choices. The worker never needs a plaintext branch on the flag.

[Selector source](../prokyonfhe/selector/early.cpp) · [Input packing and checks](../prokyonfhe/selector/selector.py)

**What drove the measured gain?** Both compared workers already use this identity. The updated worker also changes conversion, groups bit counting and checks a complete reply against an owner-side replay. The 10.83% throughput increase measures the combined worker changes. It would be misleading to assign the entire improvement to the algebra.

## 2. Compute four LayerNorm outputs from three contrasts

For a row $(a,b,c,d)$ with mean $m$, the four deviations sum to zero. Choose these three signed sums.

$$
u=(a+b-c-d)/4,\quad v=(a-b+c-d)/4,\quad w=(a-b-c+d)/4
$$

Reconstruct the centered row using only additions and subtractions.

$$
(a-m,b-m,c-m,d-m)=(u+v+w,\ u-v-w,\ -u+v-w,\ -u-v+w)
$$

When the four squares are added, the mixed terms cancel. The population variance is therefore

$$
V=\tfrac14\sum_i(x_i-m)^2=u^2+v^2+w^2.
$$

For $(-1,0,0,1)$ the contrasts are $(-0.5,-0.5,0)$. Their squared sum is $0.5$. Normalization multiplies all three by the same approximation to $1/\sqrt{V+10^{-5}}$ and uses the same signed additions to recover the four outputs. The result is approximately $(-1.41420,0,0,1.41420)$.

This layout needs three encrypted squares for the variance and three final products with the inverse standard deviation. A direct four-deviation implementation uses four of each. Because the columns use corresponding slots in separate ciphertexts, these signed sums need no slot rotations in this layout. It trades more ciphertexts for simpler data movement.

The degree-12 inverse-square-root evaluation shifts the argument to $t=V+10^{-5}-0.625$. It builds $y=t^2+h t$ and shares $y^2$ across three factors of the form $y^2+A_j y+B_j t+C_j$. The product of those quartics plus a low-degree residual supplies the approximation. The worker rescales the retained rows, then combines the terminal products in a single pass.

[See layernorm, contrasts, quartic and leaf in the optimized worker](../prokyonfhe/nonlinear/candidate.inc)

## 3. Center Softmax before approximating the reciprocal

Subtract the mean of the four logits. This leaves exact Softmax unchanged because multiplying all four exponentials by the same factor cancels during division. The centered logits lie in $[-1.5,1.5]$ under the input contract.

Write $e_i$ for the exponential of a centered logit and $t=(e_1+e_2+e_3+e_4)/4$. Then

$$
p_i=\frac{e_i}{4t}=\frac14+(e_i-t)\frac{1}{4t}.
$$

ProkyonFHE approximates $1/(4t)$ with a degree-five polynomial $Q(t)$ on a bounded interval. It multiplies the shared reciprocal term by **the deviation from the mean exponential**. The reciprocal approximation error is multiplied by $e_i-t$. It has less influence near the mean and the deviations sum to zero. This statement isolates reciprocal error. Exponential approximation and CKKS rounding still contribute.

The worker computes the first three outputs and sets $p_4=1-p_1-p_2-p_3$. An exact sum alone would be a weak accuracy check. The owner checks every coordinate, including the reconstructed one, against the FP64 reference.

### Sharing a degree-eight exponential

The coefficient generator fits an eighth-degree polynomial $P(x)$ and rewrites it using a shifted square $z=(x+r)^2+s$. For precomputed public constants it has the form

$$
P(x)=a_8\left[(z^2+b x+c)(z^2+d z+e x+f)+g\right].
$$

The second factor can start from the first factor's shared nonconstant part and add only the difference. The worker forms $z^2$ once. The generator expands the factorization and checks it against the original coefficients. This preserves the fitted polynomial, while the polynomial itself remains an approximation to the exponential.

[Coefficient construction](../prokyonfhe/nonlinear/fixtures.py) · [Reciprocal fit](../prokyonfhe/nonlinear/algebra.py) · [Native evaluation](../prokyonfhe/nonlinear/candidate.inc)

## 4. Why the final implementation is faster

The CPU reference already contained these algebraic forms. The last measured improvement came from **how the worker schedules and stores them**. Independent Softmax jobs release their consumers as soon as their inputs are available. LayerNorm reads live rows directly. The worker combines pairs of public evaluation-key products before storing their accumulators, and the [forward transform](../prokyonfhe/nonlinear/bothntt.hpp) keeps its last four stages in vector registers.

A separate CPU profile attributed 44.5% of worker CPU time to relinearization and 23.5% to rescaling. Forward transforms accounted for 38.0% of total CPU time **inside those categories**. Adding the three percentages would double-count work. The new caches added about 34.6 ms at construction and 37.69 MiB of live array data per worker. Persistent batches benefit most.

One rejected change replaced a polynomial branch with small integer coefficients. It removed 16 rescaling operations and passed plaintext checks, but two of seven encrypted boundary launches exceeded the $10^{-6}$ error threshold. The release keeps the earlier fit.

See [the GPU implementation history](GPU-STUDIES.md) for the separate CUDA work. Its refresh improvements come from kernel fusion, data layout and scheduling. The CPU Softmax identities do not explain the GPU refresh time.
