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

#include "SLL.h"

namespace gbbs {
template <class Graph>
double SearchLinkedList_runner(Graph& G, commandLine P) {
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
  long batch_size = P.getOptionLongValue("-b", 1);
  bool compare_exact = P.getOption("-stats");
  bool nonlinearizable = P.getOption("-nonlin");
  bool optimized_insertion = P.getOption("-ins-opt");
  bool get_size = P.getOption("-size");


  // Options for the approximation algorithm
  //size_t reader_threads = P.getOptionIntValue("-readers", num_workers());
  size_t reader_threads = P.getOptionIntValue("-readers", 15);

  double percentile = P.getOptionDoubleValue("-percentile", 0.9);

  /*
  const char* const init_graph_file(P.getOptionValue("-init_graph_file"));

  bool use_dynamic = (input_file && input_file[0]);
  using W = typename Graph::weight_type;

  size_t offset = 0;
  if (use_dynamic && init_graph_file) {

  }
  */

  // number of batches 10^2 ~ 10^6
  // total number of elements 10^6 ~ 10^9
  timer total; total.start();
  for (size_t n = 1e4; n <= 1e4; n *= 10) {
    for (size_t tot_n = 1e5; tot_n <= 1e6; tot_n *= 10) {
      BatchValues batch_value_list;
      fill_batch_values(batch_value_list, tot_n);
      timer1 t; t.start();
      std::cout << "### Running SLL for batch size of " << tot_n/n << " , having " << n << " batches. Total element: " << tot_n << std::endl;
      RunSLL(batch_value_list, n, tot_n / n, 0, reader_threads, percentile);
      // BatchValues& batch_values, size_t input_size, long batch_size, size_t offset, size_t num_reader_threads
      double tt = t.stop();
      std::cout << "### Running Time for size " << n << " : " << tt << std::endl << std::endl;
    }
  }
  double totalt = total.stop();
  std::cout << "### Total running time : " << totalt << std::endl;
  return totalt;
}
}  // namespace gbbs

generate_symmetric_main(gbbs::SearchLinkedList_runner, false);
