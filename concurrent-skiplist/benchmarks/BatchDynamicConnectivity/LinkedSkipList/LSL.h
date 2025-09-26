#include <unordered_set>
#include <stack>
#include <limits.h>
#include <ctime>
#include <pthread.h>
#include <fstream>
#include <string>
#include <iostream>

#include "gbbs/gbbs.h"
#include "gbbs/dynamic_graph_io.h"
#include "gbbs/helpers/sparse_table.h"
#include "benchmarks/KCore/JulienneDBS17/KCore.h"
#include "oneapi/tbb/concurrent_unordered_map.h"


namespace gbbs {

struct Value {
    int val;
    //bool insert;

    Value() {}
    Value(int _val) : val(_val) {}
};

struct BatchValues {
    std::vector<Value> values;
};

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


struct LSL {

    //global variable
    size_t max_height = 26;

    struct Node {
        int key;
        size_t height;

        using heights_array = sequence<Node*>;
        heights_array next;

        // constructor
        Node() : key(INT_MIN), height(0) {}

        Node(int val, size_t _h, sequence<Node*> _next) : key(val), height(_h) {
            next.resize(_h);
            parallel_for(0, _h, [&](size_t i) {
                next[i] = _next[i];
            });
        }

        inline void set_next_pointer(size_t level, Node* _next) {
            next[level] = _next;
        }

        inline bool CASnext(size_t level, Node* old_next, Node* new_next) {
            return gbbs::atomic_compare_and_swap(&next[level], old_next, new_next);
        }

        inline Node* get_next(size_t level) {
            return next[level];
        }
    };

    Node* tail = new Node(INT_MAX, max_height, sequence<Node*>((size_t)max_height, nullptr));
    Node* head = new Node(INT_MIN, max_height, sequence<Node*>((size_t)max_height, tail));

    size_t num;
    parlay::random rng = parlay::random(std::chrono::steady_clock::now().time_since_epoch().count());

    std::unordered_map<size_t, std::pair<std::time_t, std::time_t>> hashmp;
    // value, <insert time, read time

    LSL(): num(0) {}

    LSL(size_t _n): num(_n) {}

    std::pair<sequence<Node*>, sequence<Node*>> finds(int key) {
        sequence<Node*> preds(max_height, nullptr);
        sequence<Node*> succs(max_height, nullptr);
        auto pred = head;
        for (int lev = max_height - 1; lev >= 0; lev--) {
            auto curr = pred->next[lev];
            while (curr->key < key) {
                pred = curr;
                curr = pred->next[lev];
            }
            preds[lev] = pred;
            succs[lev] = curr;
            //std::cout<<preds[lev]->key<<succs[lev]->key<<std::endl;
        }
        return {preds, succs};

    }

    bool contains(int key) {
        auto [preds, succs] = finds(key);
        return succs[0]->key == key;
    }

    size_t rand_height(size_t index) {

        rng.fork(index);
        rng = rng.next();
        auto rand_val = rng.rand() % UINT_E_MAX;
        rng = rng.next();

        size_t cur_height = 1;
        while (rand_val & 1) {
                rand_val >>= 1;
                cur_height++;
        }

        return std::min(cur_height, max_height);
    }

    void batch_insert(sequence<int> k) {
        //initialize array results of size n
        //initialize 2d-array preds of size max height x n
        // k = parlay::remove_duplicates(parlay::sort(k));
        size_t len = k.size();
        sequence<bool> results(len);
        sequence<sequence<std::pair<Node*, Node*>>> preds(max_height, sequence<std::pair<Node*, Node*>>(len, {nullptr, nullptr}));

        //Phase 1: finding inserting points
        parallel_for(0, len, [&](size_t i) {
            auto [p, s] = finds(k[i]);
            if(s[0]->key != k[i]) { //already in the set
                auto height = rand_height(i);
                auto n = new Node(k[i], height, s);
                for (size_t j = 0; j < max_height; j++) {
                    if (j < height) preds[j][i] = {p[j], n};
                    else preds[j][i] = {p[j], nullptr};
                }
            }
        });

        //Phase 2: sorting insertion points
        //parallel for every row of preds, sort that row first by p.key, second by n.key
        parallel_for(0, max_height, [&](size_t i) {
            auto& row = preds[i];
            // filter only valid entries
            auto filtered = parlay::filter(row, [](const std::pair<Node*, Node*>& p) {
                return p.first != nullptr && p.second != nullptr;
            });

            parlay::sort_inplace(filtered, [&](const std::pair<Node*, Node*>& a, const std::pair<Node*, Node*>& b) {
                if (a.first->key != b.first->key) return a.first->key < b.first->key;
                return a.second->key < b.second->key;
            });

            preds[i] = std::move(filtered);
        });

        //Phase 3: linking
        for (size_t lev = 0; lev < max_height; lev++) {
            auto P = preds[lev];
            auto curlen = P.size();
            parallel_for(0, curlen, [&](size_t i){
                auto n = P[i].second;
                if(n != nullptr && n->height >= lev+1) {
                    if(i+1 != curlen && P[i].first == P[i+1].first) {
                        n->next[lev] = P[i+1].second;
                    }
                    if(i == 0 || P[i-1].first != P[i].first) {
                        P[i].first->next[lev] = n;
                    }
                }
            });
        }

    }

    void batch_delete(sequence<int> k) {
        // k = parlay::remove_duplicates(parlay::sort(k));
        size_t len = k.size();
        parlay::sequence<tbb::concurrent_unordered_map<Node*, Node*>> preds(max_height);
        parlay::sequence<parlay::sequence<Node*>> cur_seq(max_height, parlay::sequence<Node*>(len+1, nullptr));
        //Phase 1: finding deletion points
        parallel_for(0, len, [&](size_t i) {
            auto [p, s] = finds(k[i]);

            if(!(s[0] == nullptr || s[0]->key != k[i])) {
                auto target = s[0];
                for (size_t lev = 0; lev < target->height; lev++) {
                    preds[lev].insert({target, p[lev]});
                    cur_seq[lev][i] = target;
                }
            }
        });

        //Phase 2: deleting by groups
        for (int lev = max_height - 1; lev >= 0; lev--) {
            auto P = preds[lev];
            auto filtered_seq = parlay::filter(cur_seq[lev], [&](const Node* p) {
                return p != nullptr;
            });

            size_t cnt = filtered_seq.size();
            parallel_for(0, cnt, [&](size_t i) {
                auto n = filtered_seq[i];
                auto p = P[n];
                if (P.find(p) == P.end()) { // n is first in this deletion group
                    auto last = n->next[lev];
                    while (P.find(last) != P.end()) {
                        last = last->next[lev];
                    }
                    p->next[lev] = last;
                }
            });
        }
    }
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

inline void RunLSL (BatchValues& batch_values, size_t total_size, long batch_size, size_t offset,
        size_t num_reader_threads, double percentile) {
    //total_size is # of elements total
    //batch_size is # of elements in each batch
    auto lsl = LSL();

    auto batch = batch_values.values; //std::vector<Values>
    size_t num_insertion_flips = 0;
    size_t num_deletion_flips = 0;
    size_t max_val = 0;

    std::cout << "Barrier is initializing" << std::endl;
    volatile struct {
        volatile uint64_t flag = 0;
        char padding[64 - sizeof(uint64_t)];
    } stop;

    std::atomic<uintE> counter_seq[num_reader_threads];
    gbbs::sequence<double> avg_error_seq = gbbs::sequence<double>(num_reader_threads, 0.0);
    gbbs::sequence<double> max_error_seq = gbbs::sequence<double>(num_reader_threads, 0.0);
    gbbs::sequence<double> non_zero_error_seq = gbbs::sequence<double>(num_reader_threads, 0.0);
    gbbs::sequence<std::vector<double>> latency_seq = gbbs::sequence<std::vector<double>>(num_reader_threads);
    gbbs::sequence<size_t> zero_latency_seq = gbbs::sequence<size_t>(num_reader_threads, 0);
    std::thread read_thread_seq[num_reader_threads];

    size_t main_counter = 0, result_true = 0;
    barrier_t* sync_point = new barrier_t();
    barrier_t* sync_point_end = new barrier_t();
    barrier_init(sync_point, num_reader_threads + 1);
    barrier_init(sync_point_end, num_reader_threads + 1);

    double total_insertion_time = 0.0, total_deletion_time = 0.0;

    for (size_t thread_i = 0; thread_i < num_reader_threads; thread_i++) {
        read_thread_seq[thread_i] = std::thread([sync_point, sync_point_end, &read_thread_seq, &lsl, &stop,
            &counter_seq, &avg_error_seq, &max_error_seq, &zero_latency_seq, &latency_seq, &non_zero_error_seq, thread_i, &result_true] {
                std::cout << "Thread " << thread_i << " is waiting" << std::endl;
                barrier_cross(sync_point);
                std::cout << "Thread " << thread_i << " is running" << std::endl;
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

                    auto result = lsl.contains(safe_val);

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
    // First, insert up to batch size
    for (size_t i = 0; i < total_size; i += batch_size) {
        auto end_size = std::min(i + batch_size, total_size);
        auto insertions = parlay::make_slice(batch.begin() + i, batch.begin() + end_size);
        parlay::sequence<int> batch_insertions = parlay::tabulate(insertions.size(),
                [&] (size_t j) {
            return insertions[j].val;
        });

        timer1 t; t.start();
        lsl.batch_insert(batch_insertions);
        double insertion_time = t.stop();
        total_insertion_time += insertion_time;
    }

    std::cout << "Insertion completed" << std::endl;

    for (size_t i = total_size; i < total_size*2; i += batch_size) { //10^5 batch size, 10^9 total element

        auto end_size = std::min(i + batch_size, total_size*2);
        auto deletions = parlay::make_slice(batch.begin() + i, batch.begin() + end_size);
        parlay::sequence<int> batch_deletions = parlay::tabulate(deletions.size(),
                [&] (size_t j) {
            return deletions[j].val;
        });
        timer1 t; t.start();
        lsl.batch_delete(batch_deletions);

        double deletion_time = t.stop();
        total_deletion_time += deletion_time;


        //std::cout << "### Batch Running Time: " << tt << std::endl;
        //std::cout << "### Deletion Running Time: " << deletion_time << std::endl;
        //std::cout << "### Batch Num: " << end_size - offset << std::endl;
        //if (i == batch.size() / 4) std::cout << "25 percent completed" << std::endl;
        //if (i == batch.size() / 2) std::cout << "50 percent completed" << std::endl;
        //if (i == batch.size() * 3 / 4) std::cout << "75 percent completed" << std::endl;
    }

    stop.flag = 1;
    double overall_time = overall_timer.stop();
    barrier_cross(sync_point_end);
    for (size_t t_i = 0; t_i < num_reader_threads; t_i++) {
        read_thread_seq[t_i].join();
    }

    std::cout << "### Total Time: " << overall_time << std::endl;

    //latency?
    size_t latency_sequence_size = 0;
    for (size_t t_i = 0; t_i < num_reader_threads; t_i++) {
        main_counter += counter_seq[t_i].load(std::memory_order_acquire);
        latency_sequence_size += latency_seq[t_i].size();
    }

    gbbs::sequence<double> latencies = gbbs::sequence<double>(latency_sequence_size, 0);
    size_t total_latency_zeros = 0;
    size_t cnt = total_size / batch_size;

    size_t cur_count = 0;
    for (size_t t_i = 0; t_i < num_reader_threads; t_i++) {
        parallel_for(0, latency_seq[t_i].size(), [&] (size_t j){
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
        std::cout << "### Average Insertion Time: " << total_insertion_time/cnt << std::endl;
        std::cout << "### Average Deletion Time: " << total_deletion_time/cnt << std::endl;
    }

    std::cout << "### result true: " << result_true << std::endl;
}

}  // namespace gbbs
