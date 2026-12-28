#ifndef BRANCH_LTAGE_H
#define BRANCH_LTAGE_H

#include <array>
#include <bitset>
#include <cmath>
#include <cstdint>
#include <vector>

#include "instruction.h"
#include "modules.h"

class ltage : public champsim::modules::branch_predictor
{
private:
    static constexpr int MAX_GHR_LEN = 644;

    struct Config {
        int num_components = 13;       // 1 bimodal + 12 tagged tables
        int base_table_size = 16384;   // 2^14
        double alpha = 1.5;
        int L1 = 4;
        int max_history = 640;

        int tag_widths[12] = {7, 8, 9, 10, 10, 11, 12, 13, 14, 15, 15, 15};
        int table_sizes[12] = {1024, 2048, 2048, 2048, 1024, 1024, 1024, 512, 512, 512, 512, 512};

        // Loop predictor configuration (256 entries, 4-way set-associative)
        int loop_table_size = 256;
        int loop_associativity = 4;
        int loop_confidence_threshold = 3;
        int path_history_bits = 16;
    } cfg;

    struct FoldedHistory {
        uint32_t comp = 0;
        int comp_len = 0;
        int orig_len = 0;
        int outpoint = 0;

        void init(int orig, int comp_bits) {
            comp = 0;
            orig_len = orig;
            comp_len = comp_bits;
            outpoint = orig_len % comp_len;
        }

        void update(const std::bitset<MAX_GHR_LEN>& ghr) {
            comp = (comp << 1) | (ghr[0] ? 1u : 0u);
            comp ^= (ghr[orig_len] ? (1u << outpoint) : 0u);
            comp ^= (comp >> comp_len);
            comp &= ((1u << comp_len) - 1u);
        }
    };

    struct TaggedEntry {
        int8_t ctr = 0;   // 3-bit signed: [-4, 3]
        uint16_t tag = 0; // Partial tag
        uint8_t u = 0;    // 2-bit useful counter: [0, 3]
        bool valid = false;
    };

    struct BimodalEntry {
        uint8_t ctr = 2;  // 2-bit saturating: [0, 3]
    };

    struct LoopEntry {
        uint32_t past_iter = 0;
        uint32_t curr_iter = 0;
        uint16_t tag = 0;
        uint8_t conf = 0; // [0, 3]
        uint8_t age = 0;  // [0, 255]
        bool valid = false;
    };

    // TAGE tables and folded histories
    std::vector<BimodalEntry> bimodal_table;
    std::vector<std::vector<TaggedEntry>> tagged_tables;
    std::vector<int> history_lengths;
    std::vector<int> tag_widths;
    std::vector<int> table_sizes;
    std::vector<FoldedHistory> idx_fh;
    std::vector<FoldedHistory> tag_fh0;
    std::vector<FoldedHistory> tag_fh1;

    // Loop predictor (direct set-associative, no unordered_map)
    int loop_num_sets = 64;
    std::vector<std::vector<LoopEntry>> loop_table;

    // Global & path history
    std::bitset<MAX_GHR_LEN> global_history;
    uint32_t path_history = 0;

    // USE_ALT_ON_NA (4-bit signed: [-8, 7])
    int8_t use_alt_on_na_counter = 0;

    // Reset and LFSR state
    uint64_t reset_counter = 0;
    bool reset_msb_phase = true;
    uint64_t lfsr_state = 0x123456789ABCDEF0ULL;

    // Cached prediction metadata
    int provider_comp = 0;
    int alt_comp = 0;
    uint32_t provider_idx = 0;
    uint32_t alt_idx = 0;
    bool provider_pred = false;
    bool alt_pred = false;
    bool tage_pred = false;

    int loop_hit_set = -1;
    int loop_hit_way = -1;
    bool loop_used = false;
    bool loop_pred_val = false;
    bool final_pred = false;
    uint64_t last_predicted_ip = 0;

    // Statistics
    uint64_t predictions = 0;
    uint64_t tag_hits = 0;
    uint64_t base_used = 0;
    uint64_t allocations = 0;
    uint64_t loop_predictions = 0;
    uint64_t loop_correct = 0;
    uint64_t loop_wrong = 0;
    uint64_t state_mismatches = 0;

    // Helpers
    static int8_t sat_update(int8_t val, bool inc, int8_t min_v, int8_t max_v);
    uint64_t lfsr();
    uint32_t compute_index(uint64_t pc, int component) const;
    uint16_t compute_tag(uint64_t pc, int component) const;
    uint32_t loop_set_idx(uint64_t pc) const;
    uint16_t loop_tag(uint64_t pc) const;
    int find_loop_way(uint64_t pc, uint32_t set) const;
    void update_loop(uint64_t pc, bool taken, bool mispred);
    void periodic_reset();
    void initialize_predictor();

public:
    explicit ltage(O3_CPU* cpu) : champsim::modules::branch_predictor(cpu) {
        initialize_predictor();
    }

    ~ltage() {
        if (predictions > 0) print_stats();
    }

    bool predict_branch(champsim::address ip);
    void last_branch_result(champsim::address ip, champsim::address branch_target, bool taken, uint8_t branch_type);

    void print_config() const;
    void print_stats() const;
};

#endif
