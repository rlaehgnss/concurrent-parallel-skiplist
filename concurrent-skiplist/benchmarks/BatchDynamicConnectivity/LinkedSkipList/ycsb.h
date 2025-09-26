#include <unordered_set>
#include <stack>
#include <limits.h>
#include <ctime>
#include <pthread.h>
#include <fstream>
#include <string>
#include <iostream>
#include <cstdint>
#include <cstring>
#include <condition_variable>
#include <mutex>

#include "gbbs/gbbs.h"
#include "gbbs/dynamic_graph_io.h"
#include "gbbs/helpers/sparse_table.h"
#include "benchmarks/KCore/JulienneDBS17/KCore.h"
#include "oneapi/tbb/concurrent_unordered_map.h"


namespace gbbs {


struct LSL {

    //global variable
    size_t max_height = 32;

    struct Node {
        uint64_t key;
        size_t height;

        using heights_array = sequence<Node*>;
        heights_array next;

        // constructor
        Node() : key(0), height(0) {}

        Node(uint64_t val, size_t _h, sequence<Node*> _next) : key(val), height(_h) {
            next = _next;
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
    
    Node* tail = new Node(UINT64_MAX, max_height, sequence<Node*>((size_t)32, nullptr));
    Node* head = new Node(0, max_height, sequence<Node*>((size_t)32, tail));

    size_t num;
    parlay::random rng = parlay::random(std::chrono::steady_clock::now().time_since_epoch().count());

    std::unordered_map<size_t, std::pair<std::time_t, std::time_t>> hashmp;
    // value, <insert time, read time

    LSL(): num(0) {}

    LSL(size_t _n): num(_n) {}

    std::pair<sequence<Node*>, sequence<Node*>> finds(uint64_t key) {
        sequence<Node*> preds(32, nullptr);
        sequence<Node*> succs(32, nullptr);
        auto pred = head;
        for (int lev = 31; lev >= 0; lev--) {
            auto curr = pred->next[lev];
            while (curr->key < key) {
                pred = curr;
                curr = curr->next[lev];
            }
            preds[lev] = pred;
            succs[lev] = curr;
            //std::cout<<preds[lev]->key<<succs[lev]->key<<std::endl;
        }
        return {preds, succs};
        
    }

    bool contains(uint64_t key) {
        auto [preds, succs] = finds(key);
        auto leaf = succs[0];
        return leaf->key == key;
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

        return std::min(cur_height, max_height-1);
    }

    sequence<bool> batch_insert(parlay::sequence<uint64_t> k) {
        //initialize array results of size n
        //initialize 2d-array preds of size max height x n
        //k = parlay::remove_duplicates(parlay::sort(k));
        size_t len = k.size();
        sequence<bool> results(len);
        sequence<sequence<std::pair<Node*, Node*>>> preds(max_height, sequence<std::pair<Node*, Node*>>(len, {nullptr, nullptr}));

        //Phase 1: finding inserting points
        parallel_for(0, len, [&](size_t i) {
            auto [p, s] = finds(k[i]);
            if(s[0]->key == k[i]) { //already in the set
                results[i] = false; //NOTOK
            }
            else {
                auto height = rand_height(i);
                auto n = new Node(k[i], height, s);
                for (size_t j = 0; j < max_height; j++) {
                    if (j < height) preds[j][i] = {p[j], n};
                    else preds[j][i] = {p[j], nullptr};
                }
            }
        });

        sequence<sequence<std::pair<Node*, Node*>>> filtered(max_height);

        //Phase 2: sorting insertion points
        //parallel for every row of preds, sort that row first by p.key, second by n.key
        parallel_for(0, max_height, [&](size_t i) {
            auto& row = preds[i];
            // filter only valid entries
            filtered[i] = parlay::filter(row, [](const std::pair<Node*, Node*>& p) {
                return p.first != nullptr && p.second != nullptr;
            });

            parlay::sort_inplace(filtered[i], [&](const std::pair<Node*, Node*>& a, const std::pair<Node*, Node*>& b) {
                if (a.first->key != b.first->key) return a.first->key < b.first->key;
                return a.second->key < b.second->key;
            });

        });

        //Phase 3: linking
        for (size_t lev = 0; lev < max_height; lev++) {
            auto& P = filtered[lev];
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
                    results[i] = true;
                }
            });
        }
    
        return results;
    }

    sequence<bool> batch_delete(parlay::sequence<uint64_t> k) {
        //k = parlay::remove_duplicates(parlay::sort(k));
        size_t len = k.size();
        sequence<bool> results(len, true);
        parlay::sequence<tbb::concurrent_unordered_map<Node*, Node*>> preds(max_height);
        parlay::sequence<parlay::sequence<Node*>> cur_seq(max_height, parlay::sequence<Node*>(len+1, nullptr));
        //Phase 1: finding deletion points
        parallel_for(0, len, [&](size_t i) {
            auto [p, s] = finds(k[i]);

            if(s[0] == nullptr || s[0]->key != k[i]) {
                results[i] = false;
            }
            else {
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
        return results;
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


inline void RunLSL (size_t total_size, long batch_size, size_t offset, 
        size_t num_reader_threads, double percentile) {
    //total_size is # of elements total
    //batch_size is # of elements in each batch
    auto lsl = LSL();
    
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
    std::vector<uint64_t> insert_keys;
    std::vector<uint64_t> read_keys[505];
    size_t bs = 1, ri = 0;
    while(count < total_size && infile_txn.good()) {
        infile_txn >> op >> key;
        if (op.compare(insert) == 0) {
            insert_keys.push_back(key);
        }
        else if (op.compare(read) == 0) {
            read_keys[ri].push_back(key);
        }
        else {
            std::cout << "UNRECOGNIZED CMD!" << std::endl;
            return;
        }

        if (insert_keys.size() == bs*batch_size) {
            bs++;
            ri++;
        }
    }
    if(read_keys[ri].empty() == false) ri++;

    std::cout << "### Load Phase Inserted Keys: " << init_keys.size() << std::endl;
    std::cout << "### Running Phase Inserted Keys: " << insert_keys.size() << std::endl;

    std::cout << "Reader thread initializing" << std::endl;
    std::atomic<bool> stop_flag{false};

    // Single reader thread variables
    std::atomic<size_t> read_counter{0};
    std::vector<double> latencies;
    std::atomic<size_t> zero_latencies{0};
    std::atomic<size_t> result_true{0};
    
    double total_insertion_time_load = 0.0, total_insertion_time_run = 0.0;
    std::vector<double> vec_insert_time_load, vec_insert_time_run;

    std::cout << "Main thread batch is Waiting" << std::endl;
    timer1 overall_timer; overall_timer.start();
    std::cout << "Main thread batch started" << std::endl;

    // First, insert up to total size (Load Phase)
    for (size_t i = 0; i < total_size; i += batch_size) {
        auto end_size = std::min(i + batch_size, total_size);
        auto insertions = parlay::make_slice(init_keys.begin() + i, init_keys.begin() + end_size);
        parlay::sequence<uint64_t> batch_insertions = parlay::tabulate(insertions.size(),
                [&] (size_t j) {
            return insertions[j];
        });

        timer1 t; t.start();
        auto insert_result = lsl.batch_insert(batch_insertions);
        double insertion_time = t.stop();
        total_insertion_time_load += insertion_time;
        vec_insert_time_load.push_back(insertion_time);
    }
    std::cout << "Load phase insertion completed" << std::endl;

    // Simple synchronization for single reader thread
    struct BatchSync {
        std::atomic<bool> insert_ready{false};
        std::atomic<bool> insert_done{false};
        std::atomic<bool> reads_done{false};
    };

    std::vector<BatchSync> batch_sync(ri);

    // Create single reader thread
    std::thread reader_thread([&batch_sync, &lsl, &stop_flag, &read_keys, &ri, 
        &read_counter, &latencies, &zero_latencies, &result_true] {
            std::cout << "Reader thread is starting" << std::endl;
            
            size_t local_batch_index = 0;
            size_t local_result_true = 0;
            size_t local_zero_latencies = 0;
            std::vector<double> local_latencies;

            while (!stop_flag.load(std::memory_order_acquire) && local_batch_index < ri) {
                // Wait for insert to be ready for this batch
                while (!batch_sync[local_batch_index].insert_ready.load(std::memory_order_acquire) && 
                       !stop_flag.load(std::memory_order_acquire)) {
                    std::this_thread::yield();
                }

                if (stop_flag.load(std::memory_order_acquire)) break;

                const auto& current_reads = read_keys[local_batch_index];
                
                // Perform all reads for this batch sequentially
                for (size_t i = 0; i < current_reads.size(); i++) {
                    uint64_t read_key = current_reads[i];

                    timer1 read_timer; read_timer.start();
                    auto result = lsl.contains(read_key);
                    double read_latency = read_timer.stop();

                    if (read_latency > 0) {
                        local_latencies.push_back(read_latency);
                    } else {
                        local_zero_latencies++;
                    }

                    if (result) local_result_true++;
                }

                // Signal that reads are done for this batch
                batch_sync[local_batch_index].reads_done.store(true, std::memory_order_release);

                // Wait for insert to complete before moving to next batch
                while (!batch_sync[local_batch_index].insert_done.load(std::memory_order_acquire)) {
                    std::this_thread::yield();
                }

                local_batch_index++;
            }

            // Update global counters
            read_counter.store(local_latencies.size() + local_zero_latencies, std::memory_order_release);
            zero_latencies.store(local_zero_latencies, std::memory_order_release);
            result_true.store(local_result_true, std::memory_order_release);
            
            // Copy local latencies to global (thread-safe since only one reader)
            latencies = std::move(local_latencies);
            
            std::cout << "Reader thread completed" << std::endl;
    });

    auto starttime = std::chrono::system_clock::now();
    
    if (cc == 'a' || cc == 'b') { //50% find 50% insert or 95% find 5% insert
        size_t cntcnt = 0;
        for (size_t i = 0; i < insert_keys.size(); i += batch_size) {
            auto end_size = std::min(i + batch_size, insert_keys.size());
            auto insertions = parlay::make_slice(insert_keys.begin() + i, insert_keys.begin() + end_size);
            parlay::sequence<uint64_t> batch_insertions = parlay::tabulate(insertions.size(),
                    [&] (size_t j) {
                return insertions[j];
            });

            // Signal reader that insert is ready
            batch_sync[cntcnt].insert_ready.store(true, std::memory_order_release);

            // Perform the insertion
            timer1 t; t.start();
            auto insert_result = lsl.batch_insert(batch_insertions);
            double insertion_time = t.stop();
            total_insertion_time_run += insertion_time;
            vec_insert_time_run.push_back(insertion_time);

            // Mark insert as done
            batch_sync[cntcnt].insert_done.store(true, std::memory_order_release);

            // Wait for reads to complete before moving to next batch
            while (!batch_sync[cntcnt].reads_done.load(std::memory_order_acquire)) {
                std::this_thread::yield();
            }

            cntcnt++;
        }
    }
    else { //100% find
        // For read-only workload, just signal the first batch
        batch_sync[0].insert_ready.store(true, std::memory_order_release);
        batch_sync[0].insert_done.store(true, std::memory_order_release);
        while (!batch_sync[0].reads_done.load(std::memory_order_acquire)) {
                std::this_thread::yield();
            }
    }

    stop_flag.store(true, std::memory_order_release);
    double overall_time = overall_timer.stop();
    
    // Wait for reader thread to finish
    reader_thread.join();
    
    auto duration = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::system_clock::now() - starttime);
    std::cout << "### throughput: " << (1e8*1.0) / duration.count() << " ,ops/us" << std::endl;
    std::cout << "### Total Time: " << overall_time << std::endl;
    
    std::cout << "Each batch insertion time during loading phase: " << std::endl;
    for (size_t i = 0; i < vec_insert_time_load.size(); i++) {
        std::cout << vec_insert_time_load[i] << " ";
    }
    std::cout << "\n";
    std::cout << "Each batch insertion time during running phase: " << std::endl;
    for (size_t i = 0; i < vec_insert_time_run.size(); i++) {
        std::cout << vec_insert_time_run[i] << " ";
    }
    std::cout << "\n";

    // Process latency statistics
    size_t main_counter = read_counter.load(std::memory_order_acquire);
    size_t total_latency_zeros = zero_latencies.load(std::memory_order_acquire);
    size_t final_result_true = result_true.load(std::memory_order_acquire);

    if (main_counter > 0 && !latencies.empty()) {
        // Sort latencies for percentile calculations
        std::sort(latencies.begin(), latencies.end());
        
        size_t effective_latencies = latencies.size();
        size_t index_percentile = floor(percentile * effective_latencies);
        size_t index_nine_percentile = floor(0.99 * effective_latencies);
        
        std::cout << "### ###" << index_percentile << " " << index_nine_percentile << " " << total_latency_zeros << std::endl;

        std::cout << "### Main Counter: " << main_counter << std::endl;
        std::cout << "### Num Reader Threads: 1" << std::endl;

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
        
        std::cout << "### cnt: " << ri << std::endl; 
        std::cout << "### Total Loading Insertion Time: " << total_insertion_time_load << std::endl;
        std::cout << "### Total Running Insertion Time: " << total_insertion_time_run << std::endl;
        std::cout << "### Average Loading Insertion Time: " << total_insertion_time_load / (total_size / batch_size) << std::endl;
        std::cout << "### Average Running Insertion Time: " << total_insertion_time_run / ri << std::endl;
    }

    std::cout << "### result true: " << final_result_true << std::endl;
}

}  // namespace gbbs
