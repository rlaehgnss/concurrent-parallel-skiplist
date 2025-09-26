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
    //char op;
    Value(int v) : val(v){}
};

// BatchValues holds a vector of Value
struct BatchValues {
    std::vector<Value> values;
};

/*// Generate n random Value entries
void fill_batch_values(BatchValues& batch_value_list, size_t n) {
    parlay::random rng = parlay::random(std::chrono::steady_clock::now().time_since_epoch().count());
    int64_t range = int64_t(1) << 32;

    for (size_t i = 0; i < n; i++) {
        int64_t val_in_range = rng.rand() % range;
        //char insert_flag = (val_in_range % 2 == 0) ? '+' : '-';

        int64_t val = val_in_range - (int64_t(1) << 31);
        int safe_val = static_cast<int>(val);
        batch_value_list.values.emplace_back(safe_val);
        rng = rng.next();
    }
}*/

void fill_batch_values(BatchValues& batch_value_list, size_t n) {
    // Make output growth amortized O(1)
    if (batch_value_list.values.capacity() < batch_value_list.values.size() + n)
        batch_value_list.values.reserve(batch_value_list.values.size() + n);

    parlay::random rng = parlay::random(
        std::chrono::steady_clock::now().time_since_epoch().count());

    constexpr int MIN_CLUMP = 100;
    constexpr int MAX_CLUMP = 1000;
    constexpr int CLUMP_SPAN = MAX_CLUMP - MIN_CLUMP + 1;

    size_t produced = 0;

    while (produced < n) {
        // 1) Uniform clump length in [100, 1000]
        int clump_len = MIN_CLUMP + static_cast<int>(rng.rand() % CLUMP_SPAN);
        rng = rng.next();

        // Don’t exceed the requested total
        if (produced + static_cast<size_t>(clump_len) > n)
            clump_len = static_cast<int>(n - produced);

        // 2) Choose a uniform starting value so the whole clump stays in int range
        const int start_min = std::numeric_limits<int>::min();
        const int start_max = std::numeric_limits<int>::max() - (clump_len - 1);
        const int64_t span = static_cast<int64_t>(start_max) - start_min + 1;

        int64_t offset = static_cast<int64_t>(rng.rand() % static_cast<uint64_t>(span));
        rng = rng.next();

        int start = static_cast<int>(static_cast<int64_t>(start_min) + offset);

        // 3) Emit consecutive integers for this clump
        for (int j = 0; j < clump_len; ++j) {
            int v = start + j;               // guaranteed in-range by construction
            batch_value_list.values.emplace_back(v);
        }

        produced += static_cast<size_t>(clump_len);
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
        out << val.val << "\n";
    }

    out.close();
    std::cout << "Successfully wrote " << batch_value_list.values.size() << " values to " << filename << "\n";
}

int main() {
    BatchValues batch;
    size_t num_values = 2 * 1e8;  // Change this to the number you want

    fill_batch_values(batch, num_values);
    write_values_to_file(batch, "/home/dohun/concurrent-skiplist/benchmarks/BatchDynamicConnectivity/LinkedSkipList/generated_values.txt");

    return 0;
}
