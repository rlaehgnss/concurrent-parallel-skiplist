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

#include <tbb/concurrent_vector.h>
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

inline void RunSL(BatchValues& batch_values, size_t total_size, long batch_size, size_t offset, 
        size_t num_reader_threads, double percentile) {
    
    using Key = int;
    using TID = int;

    struct sl_set *set;

    ptst_subsystem_init();
    gc_subsystem_init();
    set_subsystem_init();
    set = set_new(0);

    bg_start(100);


    auto batch = batch_values.values; //std::vector<Values>
    size_t num_insertion_flips = 0;
    size_t num_deletion_flips = 0;
    size_t max_val = 0;

    std::cout << "Barrier is initializing" << std::endl;
    volatile struct {
        volatile uint64_t flag = 0;
        char padding[64 - sizeof(uint64_t)];
    } stop, stop1;

    std::atomic<size_t> counter_seq[num_reader_threads];
    parlay::sequence<double> avg_error_seq = parlay::sequence<double>(num_reader_threads, 0.0);
    parlay::sequence<double> max_error_seq = parlay::sequence<double>(num_reader_threads, 0.0);
    parlay::sequence<double> non_zero_error_seq = parlay::sequence<double>(num_reader_threads, 0.0);
    parlay::sequence<std::vector<double>> latency_seq = parlay::sequence<std::vector<double>>(num_reader_threads);
    parlay::sequence<size_t> zero_latency_seq = parlay::sequence<size_t>(num_reader_threads, 0);
    std::thread read_thread_seq[num_reader_threads];

    size_t main_counter = 0, result_true = 0;
    barrier_t* sync_point = new barrier_t();
    barrier_t* sync_point_end = new barrier_t();
    barrier_t* sync_point2 = new barrier_t();
    barrier_t* sync_point_end2 = new barrier_t();
    barrier_init(sync_point, num_reader_threads + 1);
    barrier_init(sync_point_end, num_reader_threads + 1);
    barrier_init(sync_point2, num_reader_threads + 1);
    barrier_init(sync_point_end2, num_reader_threads + 1);

    tbb::concurrent_vector<double> vec_insert_time, vec_delete_time;
    double total_insertion_time = 0.0, total_deletion_time = 0.0;

    for (size_t thread_i = 0; thread_i < num_reader_threads; thread_i++) {
        read_thread_seq[thread_i] = std::thread([sync_point, sync_point_end, &read_thread_seq, &set, &stop, 
            &counter_seq, &avg_error_seq, &max_error_seq, &zero_latency_seq, &latency_seq, &non_zero_error_seq, thread_i, &result_true] {
                //std::cout << "Thread " << thread_i << " is waiting" << std::endl;
                barrier_cross(sync_point);
                //std::cout << "Thread " << thread_i << " is running" << std::endl;
                cpu_set_t cpuset;
                CPU_ZERO(&cpuset);
                CPU_SET(thread_i, &cpuset);
                pthread_setaffinity_np(read_thread_seq[thread_i].native_handle(), sizeof(cpu_set_t), &cpuset);

                size_t my_counter = 0;

                double max_thread_error = 0.0;
                double total_thread_error = 0.0;
                size_t zero_latencies = 0;
                size_t non_zero_error = 0;
                
                size_t ifresultrue = 0;

                parlay::random rng = parlay::random(std::chrono::steady_clock::now().time_since_epoch().count() + thread_i);
                
                int64_t range = int64_t(1) << 32; // full int range = 2^33
                rng.fork(thread_i);
                while (stop.flag == 0) {
                    int64_t val_in_range = rng.rand() % range;       // random int in [0, max_range)
                    int64_t val = val_in_range - (int64_t(1) << 31);
                    int safe_val = static_cast<int>(val);
                    rng = rng.next();

                    timer1 read_timer; read_timer.start();

                    auto result = sl_contains_old(set, safe_val, 0);

                    double read_latency = read_timer.stop();

                    //std::cout << "### Read Completed : " << safe_val << " " << result << std::endl;

                    if (read_latency > 0) latency_seq[thread_i].push_back(read_latency);
                    else zero_latencies++;

                    if(result) ifresultrue++;
                    my_counter++;
                }
                

                counter_seq[thread_i].store(my_counter, std::memory_order_release);
                zero_latency_seq[thread_i] = zero_latencies;
                max_error_seq[thread_i] = max_thread_error;
                avg_error_seq[thread_i] = total_thread_error;
                non_zero_error_seq[thread_i] = non_zero_error;
                result_true = ifresultrue;

                barrier_cross(sync_point_end);
        });    
    }
    
    stop.flag = 0;
    std::cout << "Main thread batch is Waiting" << std::endl;
    timer1 overall_timer; overall_timer.start();
    barrier_cross(sync_point);
    std::cout << "Main thread batch started" << std::endl;

    timer1 t; t.start();
    parallel_for2(15, 0, total_size / batch_size, [&](const size_t &i) {
        timer1 tt; tt.start();
        for (int j = 0; j < batch_size; j++) {
            const int id = i*batch_size+j;
            sl_add_old(set, batch[id].val, 0);
        }
        double insertion_time = tt.stop();
        vec_insert_time.push_back(insertion_time);
    });
    stop.flag = 1;
    total_insertion_time = t.stop();
    std::cout << "Insertion completed" << std::endl;
    barrier_cross(sync_point_end);

    for (size_t t_i = 0; t_i < num_reader_threads; t_i++) {
        read_thread_seq[t_i].join();
    }

    size_t latency_sequence_size = 0, insertion_counter = 0;
    for (size_t t_i = 0; t_i < num_reader_threads; t_i++) {
        insertion_counter += counter_seq[t_i].load(std::memory_order_acquire);
    }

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
    
    for (size_t t_i = 0; t_i < num_reader_threads; t_i++) {
        counter_seq[t_i].store(0, std::memory_order_release);
    }

    std::thread delete_read_thread_seq[num_reader_threads];
    for (size_t thread_i = 0; thread_i < num_reader_threads; thread_i++) {
        delete_read_thread_seq[thread_i] = std::thread([sync_point2, sync_point_end2, &set, &stop1, 
            &counter_seq, &zero_latency_seq, &latency_seq, thread_i, &result_true] {
                barrier_cross(sync_point2);
                // CPU affinity
                cpu_set_t cpuset;
                CPU_ZERO(&cpuset);
                CPU_SET(thread_i, &cpuset);
                pthread_setaffinity_np(pthread_self(), sizeof(cpu_set_t), &cpuset);

                size_t my_counter = 0;
                size_t zero_latencies = 0;
                size_t ifresultrue = 0;

                parlay::random rng = parlay::random(std::chrono::steady_clock::now().time_since_epoch().count() + thread_i + 1000);
                rng.fork(thread_i);
                
                int64_t range = int64_t(1) << 32;
                         
                // Search loop during deletions
                while (stop1.flag == 0) {
                    int64_t val_in_range = rng.rand() % range;
                    int64_t val = val_in_range - (int64_t(1) << 31);
                    int safe_val = static_cast<int>(val);
                    rng = rng.next();

                    timer1 read_timer; 
                    read_timer.start();

                    auto result = sl_contains_old(set, safe_val, 0);

                    double read_latency = read_timer.stop();

                    if (read_latency > 0) {
                        latency_seq[thread_i].push_back(read_latency);
                    } else {
                        zero_latencies++;
                    }

                    if(result) ifresultrue++;
                    my_counter++;
                }
                
                counter_seq[thread_i].store(my_counter, std::memory_order_release);
                zero_latency_seq[thread_i] = zero_latencies;
                result_true += ifresultrue;

                // Wait for cleanup
                barrier_cross(sync_point_end2);
        });    
    }

    stop1.flag = 0;

    timer1 overall_timer1; overall_timer1.start();
    barrier_cross(sync_point2);
    timer1 dt; dt.start();
    parallel_for2(15, 0, total_size / batch_size, [&](const size_t &i) {
        timer1 tt; tt.start();
        for (int j = 0; j < batch_size; j++) {
            const int id = total_size + i*batch_size+j;
            sl_remove_old(set, batch[id].val, 0);
        }
        double deletion_time = tt.stop();
        vec_delete_time.push_back(deletion_time);
    });

    stop1.flag = 1;
    total_deletion_time = dt.stop();
    
    barrier_cross(sync_point_end2);
    for (size_t t_i = 0; t_i < num_reader_threads; t_i++) {
        delete_read_thread_seq[t_i].join();
    }
    double overall_time = total_insertion_time + total_deletion_time;
    std::cout << "### Total Time: " << overall_time << std::endl;
    
    /*
    std::cout << "=== After Insertions (Nohotspot Skiplist) ===" << std::endl;
    //print_all_nodes_detailed(set);
    set_print_bottom_level(set);
    set_verify_integer_storage(set);
    set_verify_sorted(set);
    set_verify_index_consistency(set);
    set_print_detailed_statistics(set);
    set_check_memory_layout(set);
    */

    //latency?
    size_t deletion_counter = 0;
    for (size_t t_i = 0; t_i < num_reader_threads; t_i++) {
        deletion_counter += counter_seq[t_i].load(std::memory_order_acquire);
        latency_sequence_size += latency_seq[t_i].size();
    }
    main_counter = insertion_counter + deletion_counter;
    parlay::sequence<double> latencies = parlay::sequence<double>(latency_sequence_size, 0);
    size_t total_latency_zeros = 0;
    size_t cnt = total_size / batch_size;
    size_t cur_count = 0;
    for (size_t t_i = 0; t_i < num_reader_threads; t_i++) {
        parlay::parallel_for(0, latency_seq[t_i].size(), [&] (size_t j){
            latencies[cur_count + j] = latency_seq[t_i][j];
        });

        cur_count += latency_seq[t_i].size();
        
        total_latency_zeros += zero_latency_seq[t_i];
    }
    if (num_reader_threads > 0) {
        parlay::sort_inplace(parlay::make_slice(latencies));
        size_t index_percentile = floor(percentile * main_counter);
        size_t index_nine_percentile = floor(0.99 * main_counter);
        std::cout << "### ###" << index_percentile << " " << index_nine_percentile << " " << total_latency_zeros << std::endl;

        std::cout << "### Main Counter: " << main_counter << std::endl;
        std::cout << "### Num Reader Threads: " << num_reader_threads << std::endl;
        std::cout << "### Throughput: " << main_counter/overall_time << std::endl;
        std::cout << "### Latency Percentile " << percentile << ": "
            << latencies[index_percentile - total_latency_zeros] << std::endl;
        std::cout << "### Latency Percentile 0.99: "
            << latencies[index_nine_percentile - total_latency_zeros] << std::endl;

        auto total_latency = parlay::reduce(latencies);
        std::cout << "### Average Latency: " << total_latency/main_counter << std::endl;
        std::cout << "### cnt: " << cnt << std::endl; 
        std::cout << "### Total Insertion Time: " << total_insertion_time << std::endl;
        std::cout << "### Total Deletion Time: " << total_deletion_time << std::endl;
        double sum_insert = 0.0;
        for (size_t i = 0; i < vec_insert_time.size(); i++) {
            //std::cout << vec_insert_time[i] << " ";
            sum_insert += vec_insert_time[i];
        }
        //std::cout << "\n";
        std::cout << "### Average Insertion Time: " << sum_insert/cnt << std::endl;
        double sum_delete = 0.0;
        for (size_t i = 0; i < vec_delete_time.size(); i++) {
            //std::cout << vec_delete_time[i] << " ";
            sum_delete += vec_delete_time[i];
        }
        //std::cout << "\n";
        std::cout << "### Average Deletion Time: " << sum_delete/cnt << std::endl;
    }
    std::cout << "### result true: " << result_true << std::endl;

    bg_stop();
		// int size = set_size(set, 1);
		// printf("Set size     : %d\n", set_size(set, 0));
		// printf("counter: %d\n", counter.load());
		gc_subsystem_destroy();
}



int main(int argc, char *argv[]) {

    size_t reader_threads = 1;
    double percentile= 0.9;
    size_t arr[6] = {1, 2, 4, 8, 15};
            for (size_t tot_n = 1e7; tot_n <= 1e7; tot_n *= 10) {
                
        for (size_t n = 1e5; n <= 1e5; n *= 10) {
                for (size_t i = 0; i <= 1; i++) {
            BatchValues batch_value_list;
            fill_batch_values(batch_value_list, tot_n * 2);
            //load_batch_values_from_file(batch_value_list, "/home/dohun/concurrent-skiplist/benchmarks/BatchDynamicConnectivity/LinkedSkipList/generated_values.txt");
            std::cout << batch_value_list.values[0].val << std::endl;
            timer1 t; t.start();
            std::cout << "### Running BSkipList for batch size of " << n << " , having " << tot_n / n << " batches. Total element: " << tot_n << std::endl;
            RunSL(batch_value_list, tot_n, n, 0, reader_threads, percentile);
            // BatchValues& batch_values, size_t input_size, long batch_size, size_t offset, size_t num_reader_threads
            double tt = t.stop();
            std::cout << "### Running Time for size " << n << " : " << tt << std::endl;
            }
        }
    }
    return 0;
}