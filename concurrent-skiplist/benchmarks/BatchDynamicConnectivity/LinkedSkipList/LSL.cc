// Usage (dynamic):
// numactl -i all ./SkipList -s -rounds 3 empty_h
// bazel run //benchmarks/BatchDynamicConnectivity/SkipList:SkipList_main -- -s -rounds 1 -s ~/gbbs-batch-dynamic/benchmarks/BatchDynamicConnectivity/SkipList/empty_h
// flags:
//   required:
//     -s : indicates that the graph is symmetric
//   optional:
//     -m : indicate that the graph should be mmap'd
//     -c : indicate that the graph is compressed
//     -rounds : the number of times to run the algorithm
//     -i : file path to the dynamic graph, with a single dynamic edge on each
//          line, in the format "<+/-> u v", where + denotes insertion, -
//          denotes deletion, and (u, v) are the vertex ids denoting the edge
//          (e.g., "+ 0 1")
//     -b : batch size (output includes time per batch, from start_size to
//          end_size)
// Note: The static graph is ignored if -i is specified.

#include "LSL.h"

namespace gbbs {
template <class Graph>
double LinkedSkipList_runner(Graph& G, commandLine P) {
  std::cout << "### Application: LDS" << std::endl;
  std::cout << "### Graph: " << P.getArgument(0) << std::endl;
  std::cout << "### Threads: " << num_workers() << std::endl;
  std::cout << "### n: " << G.n << std::endl;
  std::cout << "### m: " << G.m << std::endl;
  std::cout << "### Params: " <<  std::endl;
  std::cout << "### ------------------------------------" << std::endl;
  assert(P.getOption("-s"));

   // Load the dynamic graph options
  const std::string kInputFlag{"-i"};
  const char* const input_file{P.getOptionValue(kInputFlag)};
  const char* vals_path = P.getOptionValue("-vals");
  long batch_size = P.getOptionLongValue("-b", 4);
  bool compare_exact = P.getOption("-stats");
  bool nonlinearizable = P.getOption("-nonlin");
  bool optimized_insertion = P.getOption("-ins-opt");
  bool get_size = P.getOption("-size");

  // Options for the approximation algorithm
  size_t reader_threads = P.getOptionIntValue("-readers", 15);

  double percentile = P.getOptionDoubleValue("-percentile", 0.9);

/*
  // Load the dynamic graph
  timer t; t.start();
  uintE n = 1000;
  RunLinkedSkipList(n);
  double tt = t.stop();
*/
  size_t arr[6] = {1, 2, 4, 8, 15};
  timer total; total.start();
  //for (size_t j = 0; j <= 4; j++) {
  for (size_t n = 1e6; n <= 1e6; n *= 10) {
    for (size_t tot_n = 1e7; tot_n <= 1e7; tot_n *= 10) {
      BatchValues batch_value_list;
      fill_batch_values(batch_value_list, tot_n * 2);
      //load_batch_values_from_file(batch_value_list, vals_path);
      std::cout << batch_value_list.values[0].val << std::endl;
      timer1 t; t.start();
      std::cout << "### Running LSL for batch size of " << n << " , having " << tot_n / n << " batches. Total element: " << tot_n << std::endl;
      RunLSL(batch_value_list, tot_n, n, 0, reader_threads, percentile);
      // BatchValues& batch_values, size_t input_size, long batch_size, size_t offset, size_t num_reader_threads
      double tt = t.stop();
      std::cout << "### Running Time for size " << n << " : " << tt << std::endl;
    }
  }
//}
  double totalt = total.stop();
  std::cout << "### Total running time : " << totalt << std::endl;
  return totalt;
}
}  // namespace gbbs

generate_symmetric_main(gbbs::LinkedSkipList_runner, false);
