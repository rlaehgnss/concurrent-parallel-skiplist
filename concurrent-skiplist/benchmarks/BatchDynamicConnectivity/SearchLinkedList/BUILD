cc_library(
  name = "SLL",
  hdrs = ["SLL.h"],
  deps = [
  "//gbbs:julienne",
  "//benchmarks/KCore/JulienneDBS17:KCore_main",
  "//gbbs/helpers:sparse_table",
  "//gbbs:graph_io",
  "//gbbs:dynamic_graph_io"
  ]
)

cc_binary(
  name = "SearchLinkedList_main",
  srcs = ["SLL.cc"],
  deps = [":SLL"]
)

cc_binary(
    name = "rng",
    srcs = ["rng.cc"],
    deps = ["//gbbs:julienne",
  "//benchmarks/KCore/JulienneDBS17:KCore_main",
  "//gbbs/helpers:sparse_table",
  "//gbbs:graph_io",
  "//gbbs:dynamic_graph_io"],
)

package(
  default_visibility = ["//visibility:public"],
)
