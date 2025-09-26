#define DEBUG_PRINT 0
#define STATS 0

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <random>
#include <stdlib.h>
#include <sys/time.h>
#include <thread>
#include <vector>

#include "cxxopts.h"
#include "timers.h"
#include "ParallelTools/ParallelTools/parallel.h"

#include "common.h"
#include "tm.h"
#include "ptst.h"
#include "garbagecoll.h"
#include "lockfree.h"

#include "background.h"
#include "intset.h"
#include "tools.h"
#include <unordered_set>
#include <stack>
#include <limits.h>
#include <ctime>
#include <pthread.h>
#include <string>

#include "tbb/concurrent_vector.h"
#include "parlaylib/include/parlay/sequence.h"
#include "parlaylib/include/parlay/random.h"
#include "parlaylib/include/parlay/primitives.h"

#define NUM_THREADS 15

struct Value {
    int val;
    //bool insert;

    Value() {}
    Value(int _val) : val(_val) {}
};

struct BatchValues {
    std::vector<Value> values;
};

struct barrier_t {
  pthread_cond_t complete;
  pthread_mutex_t mutex;
  int count;
  int crossing;
};

static inline void barrier_init(barrier_t *b, int n) {
    pthread_cond_init(&b->complete, NULL);
    pthread_mutex_init(&b->mutex, NULL);
    b->count = n;
    b->crossing = 0;
}

static inline void barrier_cross(barrier_t *b) {
    pthread_mutex_lock(&b->mutex);
    /* One more thread through */
    b->crossing++;
    /* If not all here, wait */
    if (b->crossing < b->count) {
        pthread_cond_wait(&b->complete, &b->mutex);
    } else {
        pthread_cond_broadcast(&b->complete);
        /* Reset for next time */
        b->crossing = 0;
    }
    pthread_mutex_unlock(&b->mutex);
}

struct timer1 {
    std::chrono::high_resolution_clock::time_point start_time;

    void start() {
        start_time = std::chrono::high_resolution_clock::now();
    }

    double stop() {
        auto end_time = std::chrono::high_resolution_clock::now();
        return std::chrono::duration<double>(end_time - start_time).count();
    }
};


struct ThreadArgs {
	std::function<void(int, int)> func;
	int start;
	int end;
};

void *threadFunction(void *arg) {
	ThreadArgs *args = static_cast<ThreadArgs *>(arg);
	args->func(args->start, args->end);
	pthread_exit(NULL);
}

template <typename F>
inline void parallel_for2(int numThreads, size_t start, size_t end, F f) {
	pthread_t threads[numThreads];
	ThreadArgs threadArgs[numThreads];
	int per_thread = (end - start) / numThreads;

	// Create the threads and start executing the lambda function
	for (int i = 0; i < numThreads; i++) {
		threadArgs[i].func = [&f](int arg1, int arg2) {
			for (int k = arg1; k < arg2; k++) {
				f(k);
			}
		};

		threadArgs[i].start = start + (i * per_thread);
		if (i == numThreads - 1) {
			threadArgs[i].end = end;
		} else {
			threadArgs[i].end = start + ((i + 1) * per_thread);
		}
		int result =
			pthread_create(&threads[i], NULL, threadFunction, &threadArgs[i]);

		if (result != 0) {
			std::cerr << "Failed to create thread " << i << std::endl;
			exit(-1);
		}
	}

	// Wait for the threads to finish
	for (int i = 0; i < numThreads; i++) {
		pthread_join(threads[i], NULL);
	}
}

void fill_batch_values(BatchValues& batch_value_list, size_t n) {
    parlay::random rng = parlay::random(std::chrono::steady_clock::now().time_since_epoch().count()); 
    
    int64_t range = int64_t(1) << 32; // full int range = 2^33

    for (size_t i = 0; i < n; i++) {
        int64_t val_in_range = rng.rand() % range;       // random int in [0, max_range)
        //char insert_flag = (rng.rand() % 2 == 0) ? '+' : '-';  // randomly choose insert/delete

        int64_t val = val_in_range - (int64_t(1) << 31);
        int safe_val = static_cast<int>(val);
        batch_value_list.values.emplace_back(safe_val);
        rng = rng.next();
    }
}

void load_batch_values_from_file(BatchValues& batch_value_list, const std::string& filename) {
    std::ifstream infile(filename);
    if (!infile.is_open()) {
        std::cerr << "Error: Could not open file " << filename << std::endl;
        exit(1);
    }

    int val;
    while (infile >> val) {
        batch_value_list.values.emplace_back(val);
    }

    infile.close();
}


int floor_log_2(unsigned int n) {
	int pos = 0;
	if (n >= 1 << 16) {
		n >>= 16;
		pos += 16;
	}
	if (n >= 1 << 8) {
		n >>= 8;
		pos += 8;
	}
	if (n >= 1 << 4) {
		n >>= 4;
		pos += 4;
	}
	if (n >= 1 << 2) {
		n >>= 2;
		pos += 2;
	}
	if (n >= 1 << 1) {
		pos += 1;
	}
	return ((n == 0) ? (-1) : pos);
}

inline void RunSL(size_t total_size, long batch_size, size_t offset, 
        size_t num_reader_threads, double percentile) {
    
    char cc = 'a';

    std::string init_file = "/home/dohun/ycsb-data/unif_ycsb/uniform/loada_unif_int.dat";
    std::string txn_file = "/home/dohun/ycsb-data/unif_ycsb/uniform/txnsa_unif_int.dat";

    std::string insert("INSERT");
    std::string read("READ");

    std::ifstream infile_load(init_file);
    std::vector<uint64_t> init_keys;
    std::string op;
	uint64_t key;
    size_t count = 0;

    while((count < total_size) && infile_load.good()) {
        infile_load >> op >> key;
        if (op.compare(insert) != 0) {
            std::cout << "READING LOAD FILE FAIL" << std::endl;
            return;
        }
        init_keys.push_back(key);
        count++;
    }

    std::ifstream infile_txn(txn_file);
    count = 0;
    std::vector<std::pair<uint64_t, unit64_t>> run_keys;
    size_t inscnt = 0;
    while(count < total_size && infile_txn.good()) {
        infile_txn >> op >> key;
        if (op.compare(insert) == 0) {
            run_keys.push_back({1, key});
            inscnt++;
        }
        else if (op.compare(read) == 0) {
            run_keys.push_back({2, key});
        }
        else {
            std::cout << "UNRECOGNIZED CMD!" << std::endl;
            return;
        }

        count++;
    }

    std::cout << "### Load Phase Inserted Keys: " << init_keys.size() << std::endl;
    std::cout << "### Running Phase Inserted Keys: " << insert_keys.size() << std::endl;
    
    using Key = int;
    using TID = int;

    struct sl_set *set;

    ptst_subsystem_init();
    gc_subsystem_init();
    set_subsystem_init();
    set = set_new(0);

    bg_start(100);

    std::cout << "Reader thread initializing" << std::endl;
    std::atomic<bool> stop_flag{false};

    // Single reader thread variables
    std::atomic<size_t> read_counter{0};
    std::vector<double> latencies;
    std::atomic<size_t> zero_latencies{0};
    std::atomic<size_t> result_true{0};

    std::vector<double> vec_insert_time, vec_delete_time;
    double total_insertion_time = 0.0, total_deletion_time = 0.0;

    std::cout << "Main thread batch is Waiting" << std::endl;
    timer1 overall_timer; 
    overall_timer.start();
    std::cout << "Main thread batch started" << std::endl;

    timer1 tt; tt.start();
    parallel_for2(15, 0, total_size / batch_size, [&](const uint64_t &i) {
        timer1 t; t.start();
        for (size_t j = 0; j < batch_size; j++) {
            size_t id = batch_i * batch_size + j;
            sl_add_old(set, init_keys[id], 0);
        }
        auto insertion_time = t.stop();
        vec_insert_time.push_back(insertion_time);
    });
    total_insertion_time = tt.stop();

    std::cout << "Load phase insertion completed" << std::endl;

    struct sl_ptst *ptst;
    struct sl_node *temp;
    ptst = ptst_critical_enter();
    set->top = inode_new(NULL, NULL, set->head, ptst);
    ptst_critical_exit(ptst);
    set->head->level = 1;
    temp = set->head->next;
    while (temp) {
        temp->level = 0;
        temp = temp->next;
    }
    bg_start(0);
    while (set->head->level < floor_log_2(total_size)) {
        AO_nop_full();
    }
    printf("levels after rebalance: %d\n", set->head->level);
    bg_stop();

    tbb::concurrent_vector<double> run_insert;
    tbb::concurrent_vector<double> latencies;
    auto starttime = std::chrono::system_clock::now();
    parallel_for2(15, 0, total_size / batch_size, [&](const uint64_t &i) {
        timer1 t; t.start();
        for (int j = 0; j < batch_size; j++) {
            const int index = i*batch_size + j;
            uint64_t val = run_keys[index].second;
            if (run_keys[index].first == 1) {
                timer1 tt; tt.start();
                sl_add_old(set, val, 0);
                double insert_result = tt.stop();
                run_insert.push_back(insert_result);
            }
            else {
                //read
                timer1 read_timer; read_timer.start();
                sl_contains_old(set, val, 0);
                double read_result = read_timer.stop();

                if(read_result > 0) latencies.push_back(read_result);
            }
        }
    });

    stop_flag.store(true, std::memory_order_release);
    double overall_time = overall_timer.stop();

    auto duration = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::system_clock::now() - starttime);
    
    std::cout << "### throughput: " << (total_size * 2.0) / duration.count() << " ,ops/us" << std::endl;
    std::cout << "### Total Time: " << overall_time << std::endl;

    /*
    std::cout << "Each batch insertion time: " << std::endl;
    for (size_t i = 0; i < vec_insert_time.size(); i++) {
        std::cout << vec_insert_time[i] << " ";
    }
    std::cout << "\n"; */

    // Process latency statistics
    size_t main_counter = 1e8 - inscnt;

    if (main_counter > 0 && !latencies.empty()) {
        std::sort(latencies.begin(), latencies.end());
        
        size_t effective_latencies = latencies.size();
        size_t index_percentile = floor(percentile * effective_latencies);
        size_t index_nine_percentile = floor(0.99 * effective_latencies);
        
        std::cout << "### ###" << index_percentile << " " << index_nine_percentile << " " << total_latency_zeros << std::endl;

        std::cout << "### Main Counter: " << main_counter << std::endl;
        std::cout << "### Num Reader Threads: 1" << std::endl;
        std::cout << "### Throughput: " << main_counter / overall_time << std::endl;

        if (effective_latencies > 0) {
            std::cout << "### Latency Percentile " << percentile << ": "
                << latencies[std::min(index_percentile, effective_latencies - 1)] << std::endl;
            std::cout << "### Latency Percentile 0.99: "
                << latencies[std::min(index_nine_percentile, effective_latencies - 1)] << std::endl;

            double total_latency = 0.0;
            for (double lat : latencies) {
                total_latency += lat;
            }
            std::cout << "### Average Latency: " << total_latency / effective_latencies << std::endl;
        }
        size_t cnt = inscnt / batch_size;
        if(inscnt % batch_size != 0) cnt++;
        std::cout << "### cnt: " << cnt << std::endl; 
        std::cout << "### Total Loading Insertion Time: " << total_insertion_time << std::endl;
        std::cout << "### Average Loading Insertion Time: " << total_insertion_time / (total_size / batch_size) << std::endl; // *2 for load + run phases

        double run_insertion_time = 0.0;
        for (size_t i = 0; i < run_insert.size(); i++) run_insertion_time += run_insert[i];
        std::cout << "### Total Running Insertion Time: " << run_insertion_time << std::endl;
        std::cout << "### Average Running Insertion Time: " << run_insertion_time / cnt << std::endl;
    }

    //std::cout << "### result true: " << final_result_true << std::endl;

    bg_stop();
    gc_subsystem_destroy();
}


int main(int argc, char *argv[]) {

    size_t reader_threads = 15;
    double percentile= 0.9;

    for (size_t j = 1; j <= 5; j++) {
        for (size_t n = 1e5; n <= 1e5; n *= 10) {
            for (size_t tot_n = 1e8; tot_n <= 1e8; tot_n *= 10) {
            //BatchValues batch_value_list;
            //fill_batch_values(batch_value_list, tot_n * 2);
            //load_batch_values_from_file(batch_value_list, "/home/dohun/concurrent-skiplist/benchmarks/BatchDynamicConnectivity/LinkedSkipList/generated_values.txt");
            //std::cout << batch_value_list.values[0].val << std::endl;
            timer1 t; t.start();
            std::cout << "### Running BSkipList for batch size of " << n << " , having " << tot_n / n << " batches. Total element: " << tot_n << std::endl;
            RunSL(tot_n, n, 0, reader_threads, percentile);
            // BatchValues& batch_values, size_t input_size, long batch_size, size_t offset, size_t num_reader_threads
            double tt = t.stop();
            std::cout << "### Running Time for size " << n << " : " << tt << std::endl;
            }
        }
    }
    return 0;
}