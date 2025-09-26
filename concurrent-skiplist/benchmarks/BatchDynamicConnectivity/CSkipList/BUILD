cc_library(
  name = "CSkipList",
  hdrs = ["CSkipList.h"],
  deps = [
  "//gbbs:julienne",
  "//benchmarks/KCore/JulienneDBS17:KCore_main",
  "//gbbs/helpers:sparse_table",
  "//gbbs:graph_io",
  "//gbbs:dynamic_graph_io",
  ]
)

cc_binary(
  name = "CSkipList_main",
  srcs = ["CSkipList.cc"],
  deps = [":CSkipList"]
)

package(
  default_visibility = ["//visibility:public"],
)
