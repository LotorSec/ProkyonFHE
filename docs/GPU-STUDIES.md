# GPU performance and implementation history

For the latest matched results, see [A100 activations](../performance/gpu/README.md) and [B300 full-complex refresh](../performance/refresh/README.md). The measurements below describe earlier builds.

These are the original measurements. See [fresh hardware verification](VERIFICATION.md) for the reruns from GitHub.

**Where the time went** changed as the code improved. The A100 revealed the cost of moving data into an encrypted calculation. The H200 gave us a same-machine control for refresh. On the B300, the priority shifted from the refresh kernels to getting the result back to the person who requested it.

[Source for A100](../ports/a100/README.md) · [Source for H200](../ports/h200/README.md) · [B300 integration](../prokyonfhe/refresh/INTEGRATION.md) · [Historical measurements](../results/history/gpu-history.csv)

## A100 SXM4 80 GB · Combining transforms and coefficient reads

An AMD EPYC 7V12 hosted the A100. Each activation request contained 32,768 four-feature rows. With the ciphertexts already on the GPU, combining transform stages and coefficient reads reduced median time from **16.952 to 10.635 ms**, about 37%. The two paths each had 576 observations. The paired median overhead against GPU FP64 was still 788×.

The complete local cycle took 97.49 ms at the median across 16 requests. Encoding and encryption alone took 62.39 ms. This explains why reducing kernel time could only address part of the delay.

For a different workload, 28 requests in flight sustained **15.87 million verified selections/s** over one endurance run. The median of five fresh-input runs was 15.25 million/s. The A100 did not run the refresh circuit. No A100 bootstrap time can be inferred from this result.

## H200 · Two distinct refresh workloads

The first implementation used OpenFHE and FIDESlib. Refreshing one ciphertext with 16 computed real values took **19.012 ms**, down from 19.604 ms after using two decomposition digits and in-place processing. A later larger batch put 2,048 compatible records into one ciphertext. At 48.654 ms per batch that works out to 23.76 µs per record. All records still waited for the full batch.

The [H200 CUDA implementation](../ports/h200/README.md) uses Cheddar and a different, fully packed circuit. The table compares GPU code on the same host with the same host decoder and 32,768 slots.

| Computed input | Calls per build | Cheddar | ProkyonFHE | ProkyonFHE p95 | Median reduction |
|---|---:|---:|---:|---:|---:|
| Full complex | 48 | 13.764 ms | 12.650 ms | 12.671 ms | 8.1% |
| Real input through full path | 96 | 13.762 ms | 12.649 ms | 12.682 ms | 8.1% |
| Known-real input, specialized path | 96 | 13.762 ms | 9.665 ms | 9.687 ms | 29.8% |

The changes included 32-column transform scheduling, conversion tiles, a fused 32-lane kernel and reusable graph scratch space. The specialized real path leaves out the imaginary branch. It cannot replace the full-complex implementation when that component carries information.

## B300 · Preserve both complex components

![B300 comparison sessions and refresh times](refresh.svg)

### First comparison

On the same B300, the upstream Cheddar GPU control, earlier port and fused implementation took 11.595, 10.323 and 7.444 ms respectively for computed input. On direct input they took 11.599, 10.324 and 7.447 ms. Each figure pools 96 calls from three processes. The 35.8% reduction on computed input applies to this specific control.

We grouped 16 baby steps in the larger coefficient-to-slot transforms, specialized short conversion panels, fused polynomial products with related operations and sent transformed rows directly to relinearization. These changes reduced intermediate writes and kernel transitions. The test compares the complete implementations and cannot assign a precise percentage to each change.

### Scheduling and prepacking

Next we ran the real and imaginary branches concurrently, used independent CUDA streams within each branch, reorganized transform rows and prepacked reusable key data. A short screen reached 6.316 ms on computed inputs and 6.318 ms on direct inputs. It used only eight candidate calls per input type. We used the schedule as a starting point for the longer comparison below.

### Final comparison

One B300 SXM6 AC with a Xeon 6767P host, driver 595.58.03, CUDA 13.2.86 and GCC 13.3. Both builds used the stock 35-bit StC-first preset, 32,768 complex slots, eight decoder workers and matched input indices. Four rounds alternated process order. Each fresh-key process performed five warmups followed by 64 calls per domain. That gives 256 observations per cell and 1,024 total. Calls in the same process share a key.

| What was timed | Input | Tuned reference | Final median | Final p95 |
|---|---|---:|---:|---:|
| One refresh | Computed | 6.311 ms | **6.291 ms** | 6.307 ms |
| One refresh | Direct | 6.313 ms | **6.295 ms** | 6.313 ms |
| Through all three checks | Computed | 145.22 ms | **30.87 ms** | 31.57 ms |
| Through all three checks | Direct | 140.60 ms | **29.46 ms** | 30.24 ms |

The reference was already optimized. The final schedule changed the row and join settings. Two scratch reservations fell from 13 GiB combined to 6 GiB. That figure counts two allocations only. On the host we reused transform lookups, vectorized complex arithmetic and added a specialized conversion path with a fallback. Decoding three computed outputs fell from 92.74 to 11.44 ms at the median.

**Refresh** covers graph submission, execution, output copy and synchronization. **Checked latency** starts at encoding and includes encryption, any input calculation, the refresh, two further encrypted squares, decoding and three result checks. Both clocks exclude key and graph setup and remote network traffic. Computed inputs start with an encrypted square minus 0.32. Direct inputs are complex points on the unit circle. Refresh moved from level 3 to level 19 in Cheddar's numbering. The squares reached levels 18 and 17. We tested those two multiplications and make no claim about the entire remaining depth.

The additional 768 calls used a single decoder worker and different inputs. Across the 512 final candidate calls and those 768 calls, the slowest refresh was **6.3554 ms**. The largest observed absolute error across all three checks was about 0.00004283, below 0.001. None reached 5.895 ms. The original 100 µs single-ciphertext target remains open.

[1,024 comparison calls](../results/refresh-final.csv) · [768 additional calls](../results/refresh-stress.csv) · [Schedule settings](../prokyonfhe/refresh/arms.json)

## Where published work stands

Jayashankar and colleagues report 10.3 ms on H200 SXM and 6.55 ms on B300 SXM for a single GPU in [Celeritas, Table 2 and §7.1](https://arxiv.org/pdf/2612.06132). Our full-complex H200 median is higher and our final B300 medians are numerically lower. Those comparisons describe different implementations. We did not run Celeritas on these hosts.

Celeritas reports a degree-31 circuit with about 20 bits of precision and 18 remaining levels. We used a degree-30 Cheddar preset and a per-slot absolute error gate with two tested downstream products. A convincing head-to-head result needs the same workload, precision measure, remaining depth, keys, timing boundaries and hardware. Our measured Cheddar comparisons provide stronger evidence of an implementation improvement than a ranking across papers.
