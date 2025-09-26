#include <iostream>
#include <fstream>
#include <vector>
#include <ctime>
#include <cstdint>
#include <unordered_set>
#include <stack>
#include <limits.h>
#include <ctime>
#include <pthread.h>

#include "gbbs/gbbs.h"
#include "gbbs/dynamic_graph_io.h"
#include "gbbs/helpers/sparse_table.h"
#include "benchmarks/KCore/JulienneDBS17/KCore.h"

// Define Value struct based on usage
struct Value {
    int val;
    char op;
    Value(int v, char o) : val(v), op(o) {}
};

// BatchValues holds a vector of Value
struct BatchValues {
    std::vector<Value> values;
};

// Generate n random Value entries
void fill_batch_values(BatchValues& batch_value_list, size_t n) {
    parlay::random rng = parlay::random(time(0));
    int64_t range = int64_t(1) << 32;

    for (size_t i = 0; i < n; i++) {
        int64_t val_in_range = rng.rand() % range;
        char insert_flag = (val_in_range % 2 == 0) ? '+' : '-';

        int64_t val = val_in_range - (int64_t(1) << 31);
        int safe_val = static_cast<int>(val);
        batch_value_list.values.emplace_back(safe_val, insert_flag);
        rng = rng.next();
    }
}

// Write values to a file
void write_values_to_file(const BatchValues& batch_value_list, const std::string& filename) {
    std::ofstream out(filename);
    if (!out.is_open()) {
        std::cerr << "Failed to open file for writing: " << filename << "\n";
        return;
    }

    for (const auto& val : batch_value_list.values) {
        out << val.val << " " << val.op << "\n";
    }

    out.close();
    std::cout << "Successfully wrote " << batch_value_list.values.size() << " values to " << filename << "\n";
}

int main() {
    BatchValues batch;
    size_t num_values = 1000;  // Change this to the number you want

    fill_batch_values(batch, num_values);
    write_values_to_file(batch, "/mnt/c/Users/dohun/concurrent-skiplist/benchmarks/BatchDynamicConnectivity/SearchLinkedList/generated_values.txt");

    return 0;
}