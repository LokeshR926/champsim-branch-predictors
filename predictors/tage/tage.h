#ifndef BRANCH_TAGE_H
#define BRANCH_TAGE_H

#include <bitset>
#include <cmath>
#include <cstdint>
#include <vector>

#include "instruction.h"
#include "modules.h"

class tage : public champsim::modules::branch_predictor
{
private:
    static constexpr int MAX_GHR_LEN = 260;

    struct Config {
        int num_components = 8;      // 1 bimodal + 7 tagged tables
        int base_table_size = 8192;  // 2^13
        int tag_width = 11;
        int entries_per_table = 512; // 2^9
        double alpha = 2.0;
        int L1 = 5;
        int max_history = 256;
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
        uint8_t ctr = 2;  // 2-bit saturating: [0, 3], init weakly taken
    };

    // Tables and folded histories
    std::vector<BimodalEntry> bimodal_table;
    std::vector<std::vector<TaggedEntry>> tagged_tables;
    std::vector<int> history_lengths;
    std::vector<FoldedHistory> idx_fh;
    std::vector<FoldedHistory> tag_fh0;
    std::vector<FoldedHistory> tag_fh1;

    // Global & path history
    std::bitset<MAX_GHR_LEN> global_history;
    uint32_t path_history = 0;
    int8_t use_alt_on_na = 0; // 4-bit signed: [-8, 7]

    // Reset and LFSR state
    uint64_t reset_counter = 0;
    bool reset_msb_phase = true;
    uint64_t lfsr_state = 0x123456789ABCDEF0ULL;

    // Cached prediction metadata for last_branch_result
    int provider_comp = 0; // 0 = base, 1..num_components-1 = tagged
    int alt_comp = 0;
    uint32_t provider_idx = 0;
    uint32_t alt_idx = 0;
    bool provider_pred = false;
    bool alt_pred = false;
    bool final_pred = false;
    uint64_t last_predicted_ip = 0;

    // Statistics
    uint64_t predictions = 0;
    uint64_t tag_hits = 0;
    uint64_t base_used = 0;
    uint64_t allocations = 0;
    uint64_t state_mismatches = 0;

    // Helpers
    static int8_t sat_update(int8_t val, bool inc, int8_t min_v, int8_t max_v);
    uint64_t lfsr();
    uint32_t compute_index(uint64_t pc, int component) const;
    uint16_t compute_tag(uint64_t pc, int component) const;
    void periodic_reset();
    void initialize_predictor();

public:
    explicit tage(O3_CPU* cpu) : champsim::modules::branch_predictor(cpu) {
        initialize_predictor();
    }

    ~tage() {
        if (predictions > 0) print_stats();
    }

    bool predict_branch(champsim::address ip);
    void last_branch_result(champsim::address ip, champsim::address branch_target, bool taken, uint8_t branch_type);

    void print_config() const;
    void print_stats() const;
};

#endif
