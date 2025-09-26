#include <unordered_set>
#include <stack>
#include <limits.h>
#include <ctime>
#include <pthread.h>

#include "gbbs/gbbs.h"
#include "gbbs/dynamic_graph_io.h"
#include "gbbs/helpers/sparse_table.h"
#include "benchmarks/KCore/JulienneDBS17/KCore.h"


namespace gbbs {


struct Value {
    int val;
    bool insert;

    Value() {}
    Value(int _val, char _insert) : val(_val) , insert(_insert == '+') {}
};

struct BatchValues {
    std::vector<Value> values;
};

void fill_batch_values(BatchValues& batch_value_list, size_t n) {
    parlay::random rng = parlay::random(time(0)); 
    
    int64_t range = int64_t(1) << 32; // full int range = 2^32

    for (size_t i = 0; i < n; i++) {
        int64_t val_in_range = rng.rand() % range;       // random int in [0, max_range)
        char insert_flag = (val_in_range % 2 == 0) ? '+' : '-';  // randomly choose insert/delete

        int64_t val = val_in_range - (int64_t(1) << 31);
        int safe_val = static_cast<int>(val);
        batch_value_list.values.emplace_back(safe_val, insert_flag ? '+' : '-');
        rng = rng.next();
    }
}

struct SLL {


    struct Node {
        int key;
        Node* next;

        // constructor
        Node() : key(INT_MIN), next(nullptr) {}
        Node(int val, Node* p) : key(val), next(p) {}
    };

    size_t total_size = 0;
    Node* tail = new Node(INT_MAX, nullptr);
    Node* head = new Node(INT_MIN, tail);

    std::pair<Node*, Node*> find(int key) {
        Node* pred = nullptr;
        Node* curr = head;

        while(curr != nullptr && curr->key < key) {
            pred = curr;
            curr = curr->next;
        }

        return {pred, curr};
    }

    bool contains(int key) {
        auto [pred, curr] = find(key);
        return curr != nullptr && curr->key == key;
    }

    sequence<bool> batch_insert(parlay::sequence<int> k) {
        //initialize arrays results, preds of size n
        parlay::remove_duplicates(k);
        size_t len = k.size();
        sequence<bool> results(len);
        parlay::sequence<std::pair<Node*, Node*>> preds(len);
        //Phase 1: finding inserting points
        parallel_for(0, len, [&](size_t i) {
            auto [p, c] = find(k[i]);
            // std::cout<<p->key<<" "<<c->key<<" "<<k[i]<<std::endl;
            if(c != nullptr && c->key == k[i]) { //already in the set
                results[i] = false; //NOTOK
            }
            else {
                auto n = new Node(k[i], c);
                preds[i] = {p, n};
            }
        });
        //Phase 2: sorting insertion points
        //sort preds first by p.key, second by n.key (in parallel)
        preds = parlay::filter(preds, [](const std::pair<Node*, Node*>& p) {
            return p.first != nullptr && p.second != nullptr;
        });
        parlay::sort_inplace(preds, [&](const std::pair<Node*, Node*>& a, const std::pair<Node*, Node*>& b) {
            if (!a.first || !b.first) {
                std::cerr << "Null pointer detected in sort comparator!" << std::endl;
                std::abort();
            }
            if (a.first->key != b.first->key) return a.first->key < b.first->key;
            return a.second->key < b.second->key;
        });
        /*
        auto hash_fn = [&](const std::pair<Node*, Node*>& a) -> size_t {
            return std::hash<size_t>{}(a.second->key);
        };
        auto equal_fn = [&](const std::pair<Node*, Node*>& a, const std::pair<Node*, Node*>& b) -> bool {
            return a.second->key == b.second->key;
        };
        for (int i = 0; i < len; i++) std::cout<<preds[i].first->key<<" "<<preds[i].second->key<<" ";
        std::cout<<std::endl;
        preds = parlay::remove_duplicates(preds, hash_fn, equal_fn);
        */
        len = preds.size();
        total_size += len;

        //Phase 3: linking
        parallel_for(0, len, [&](size_t i) {
            auto [pred, n] = preds[i];
            if(n != nullptr)  {
                /*
                if(i != len-1 && preds[i].first != preds[i+1].first) {
                    n->next = pred->next;
                    std::cout << "end : " << n->key << " " << n->next->key << std::endl;
                }
                */
                if (i != len-1 && preds[i].first == preds[i+1].first) {
                    n->next = preds[i+1].second;
                }

                if(i == 0 || preds[i-1].first != preds[i].first) {
                    pred->next = n;
                }
                results[i] = true;
            }
        });

        return results;
    }

    sequence<bool> batch_delete(parlay::sequence<int> k) {
        parlay::remove_duplicates(k);
        size_t len = k.size();
        sequence<bool> results(len, true);
        //std::unordered_map<Node*, Node*> preds;
        parlay::sequence<std::pair<Node*, Node*>> pred_pairs(len);
        parlay::sequence<Node*> cur_seq(len);
        //Phase 1: finding deletion points
        parallel_for(0, len, [&](size_t i) {
            auto [p, c] = find(k[i]);
            if(c != nullptr && c->key == k[i]) {
                pred_pairs[i] = {c, p};
                cur_seq[i] = c;
            }
            else {
                results[i] = false;
                cur_seq[i] = nullptr;
            }
        });
        std::unordered_map<Node*, Node*> preds(pred_pairs.begin(), pred_pairs.end());
        auto filtered_seq = parlay::filter(cur_seq, [&](const Node* p) {
            return p != nullptr;
        });
        //Phase 2: deleting by groups
        size_t cnt = filtered_seq.size();
        total_size -= cnt;
        parallel_for(0, cnt, [&](size_t i) {
            auto n = filtered_seq[i];
            auto p = preds[n];
            if (preds.find(p) == preds.end()) { // n is first in this deletion group
                auto last = n;
                while (last && preds.find(last) != preds.end()) {
                    last = last->next;
                }
                p->next = last;
            }
        });

        return results;
    }

    void clear() {
        Node* curr = head;
        while (curr != nullptr) {
            Node* nxt = curr->next;  
            delete curr;
            curr = nxt;
        }

        Node* tail = new Node(INT_MAX, nullptr);
        Node* head = new Node(INT_MIN, tail);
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

inline void RunSLL (BatchValues& batch_values, size_t input_size, long batch_size, size_t offset, 
    size_t num_reader_threads, double percentile) {
    auto sll = SLL();

    auto batch = batch_values.values; //std::vector<Values>
    size_t num_insertion_flips = 0;
    size_t num_deletion_flips = 0;
    size_t max_val = 0;

    std::cout << "Barrier is initializing" << std::endl;
    volatile struct {
        volatile uint64_t flag = 0;
        char padding[64 - sizeof(uint64_t)];
    } stop;

    std::vector<std::atomic<uintE>> counter_seq(num_reader_threads);
    gbbs::sequence<double> avg_error_seq = gbbs::sequence<double>(num_reader_threads, 0.0);
    gbbs::sequence<double> max_error_seq = gbbs::sequence<double>(num_reader_threads, 0.0);
    gbbs::sequence<double> non_zero_error_seq = gbbs::sequence<double>(num_reader_threads, 0.0);
    gbbs::sequence<std::vector<double>> latency_seq = gbbs::sequence<std::vector<double>>(num_reader_threads);
    gbbs::sequence<size_t> zero_latency_seq = gbbs::sequence<size_t>(num_reader_threads, 0);
    std::vector<std::thread> read_thread_seq(num_reader_threads);

    size_t main_counter = 0, result_true = 0;
    barrier_t* sync_point = new barrier_t();
    barrier_t* sync_point_end = new barrier_t();
    barrier_init(sync_point, num_reader_threads + 1);
    barrier_init(sync_point_end, num_reader_threads + 1);

    double total_insertion_time = 0.0, total_deletion_time = 0.0;
    size_t cnt = 0;

    for (size_t thread_i = 0; thread_i < num_reader_threads; thread_i++) {
        read_thread_seq[thread_i] = std::thread([sync_point, sync_point_end, &read_thread_seq, &sll, &stop, 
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

                parlay::random rng = parlay::random(time(0) + thread_i);
                
                int64_t range = int64_t(1) << 32; // full int range = 2^33
                rng.fork(thread_i);
                while (stop.flag == 0) {
                    int64_t val_in_range = rng.rand() % range; // [0, 2^32)
                    int64_t val = val_in_range - (int64_t(1) << 31); // shift to [-2^31, 2^31 - 1]
                    int safe_val = static_cast<int>(val);
                    rng = rng.next();

                    timer1 read_timer; read_timer.start();

                    auto result = sll.contains(safe_val);

                    double read_latency = read_timer.stop();

                    if (read_latency > 0) {
                        latency_seq[thread_i].push_back(read_latency);
                    }
                    else zero_latencies++;

                    if(result) ifresultrue++;
                    my_counter++;
                }
                //std::this_thread::sleep_for(std::chrono::milliseconds(1)); 
                counter_seq[thread_i].store(my_counter, std::memory_order_release);
                zero_latency_seq[thread_i] = zero_latencies;
                max_error_seq[thread_i] = max_thread_error;
                avg_error_seq[thread_i] = total_thread_error;
                non_zero_error_seq[thread_i] = non_zero_error;
                result_true = ifresultrue;

                barrier_cross(sync_point_end);
        });    
    }
    
    // First, insert / delete everything up to offset
    if (offset != 0) {
        for (size_t i = 0; i < offset; i += 1000000) {
            auto end_size = std::min(i + 1000000, offset);
            auto insertions = parlay::filter(parlay::make_slice(batch.begin() + i,
                    batch.begin() + end_size), [&] (const Value& value){
                return value.insert;
            });
            auto deletions = parlay::filter(parlay::make_slice(batch.begin() + i,
                    batch.begin() + end_size), [&] (const Value& value){
                return !value.insert;
            });
            parlay::sequence<int> batch_insertions = parlay::tabulate(insertions.size(),
                    [&] (size_t j) {
                return insertions[j].val;
            });

            parlay::sequence<int> batch_deletions = parlay::tabulate(deletions.size(),
                    [&] (size_t j) {
                return deletions[j].val;
            });
            
            sll.batch_insert(batch_insertions); //how should i deal with the results array?
            sll.batch_delete(batch_deletions); 
        }
    }

    stop.flag = 0;
    std::cout << "Main thread batch is Waiting" << std::endl;
    timer1 overall_timer; overall_timer.start();
    barrier_cross(sync_point);
    std::cout << "Main thread batch started" << std::endl;
    std::cout << sll.total_size << std::endl;
    for (size_t i = offset; i < batch.size(); i += batch_size) { //batch.size() = 1000000, batch_size = 10000
        
        auto end_size = std::min(i + batch_size, batch.size());
        auto insertions = parlay::filter(parlay::make_slice(batch.begin() + i,
                batch.begin() + end_size), [&] (const Value& value){
            return value.insert;
        });
        auto deletions = parlay::filter(parlay::make_slice(batch.begin() + i,
                batch.begin() + end_size), [&] (const Value& value){
            return !value.insert;
        });
        parlay::sequence<int> batch_insertions = parlay::tabulate(insertions.size(),
                [&] (size_t j) {
            return insertions[j].val;
        });

        parlay::sequence<int> batch_deletions = parlay::tabulate(deletions.size(),
                [&] (size_t j) {
            return deletions[j].val;
        });
        timer1 t; t.start();
        auto insert_result = sll.batch_insert(batch_insertions);
        double insertion_time = t.stop();
        total_insertion_time += insertion_time;

        t.start();
        auto delete_result = sll.batch_delete(batch_deletions);

        double deletion_time = t.stop();
        total_deletion_time += deletion_time;
        double tt = insertion_time + deletion_time;
        cnt++;

        /*
        std::cout << "### Batch Running Time: " << tt << std::endl;
        std::cout << "### Insertion Running Time: " << insertion_time << std::endl;
        std::cout << "### Deletion Running Time: " << deletion_time << std::endl;
        std::cout << "### Batch Num: " << end_size - offset << std::endl;
        */
        if (i == batch.size() / 4) std::cout << "25 percent completed" << std::endl;
        if (i == batch.size() / 2) std::cout << "50 percent completed" << std::endl;
        if (i == batch.size() * 3 / 4) std::cout << "75 percent completed" << std::endl;
        //std::cout << cnt << " " << tt << " " << i << " " << latency_seq.size() << std::endl;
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
