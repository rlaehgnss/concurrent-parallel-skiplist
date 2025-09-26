cc_library(
  name = "LSL",
  hdrs = ["LSL.h"],
  deps = [
  "//gbbs:julienne",
  "//benchmarks/KCore/JulienneDBS17:KCore_main",
  "//gbbs/helpers:sparse_table",
  "//gbbs:graph_io",
  "//gbbs:dynamic_graph_io",
  ],
  linkopts = ["-ltbb"]
)

cc_binary(
  name = "LinkedSkipList_main",
  srcs = ["LSL.cc"],
  deps = [":LSL"]
)

cc_library(
  name = "ycsb",
  hdrs = ["ycsb.h"],
  deps = [
  "//gbbs:julienne",
  "//benchmarks/KCore/JulienneDBS17:KCore_main",
  "//gbbs/helpers:sparse_table",
  "//gbbs:graph_io",
  "//gbbs:dynamic_graph_io",
  ],
  linkopts = ["-ltbb"]
)

cc_binary(
  name = "ycsb_main",
  srcs = ["ycsb.cc"],
  deps = [":ycsb"]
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
