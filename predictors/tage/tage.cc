#include "tage.h"

#include <algorithm>
#include <iomanip>
#include <iostream>

int8_t tage::sat_update(int8_t val, bool inc, int8_t min_v, int8_t max_v) {
    if (inc)
        return (val < max_v) ? static_cast<int8_t>(val + 1) : max_v;
    return (val > min_v) ? static_cast<int8_t>(val - 1) : min_v;
}

void tage::initialize_predictor() {
    int num_tagged = cfg.num_components - 1;
    history_lengths.resize(cfg.num_components);
    history_lengths[0] = 0; // Base predictor

    for (int i = 1; i < cfg.num_components; i++) {
        history_lengths[i] = static_cast<int>(std::pow(cfg.alpha, i - 1) * cfg.L1 + 0.5);
        history_lengths[i] = std::clamp(history_lengths[i], 2, cfg.max_history);
    }

    int idx_bits = static_cast<int>(std::log2(cfg.entries_per_table));
    bimodal_table.assign(cfg.base_table_size, BimodalEntry{});
    tagged_tables.resize(num_tagged);
    idx_fh.resize(num_tagged);
    tag_fh0.resize(num_tagged);
    tag_fh1.resize(num_tagged);

    for (int i = 0; i < num_tagged; i++) {
        tagged_tables[i].assign(cfg.entries_per_table, TaggedEntry{});
        idx_fh[i].init(history_lengths[i + 1], idx_bits);
        tag_fh0[i].init(history_lengths[i + 1], cfg.tag_width);
        tag_fh1[i].init(history_lengths[i + 1], cfg.tag_width - 1);
    }

    global_history.reset();
    path_history = 0;
    use_alt_on_na = 0;
    reset_counter = 0;
    reset_msb_phase = true;
    predictions = 0;
    tag_hits = 0;
    base_used = 0;
    allocations = 0;
    state_mismatches = 0;

    print_config();
}

uint64_t tage::lfsr() {
    uint64_t bit = ((lfsr_state >> 0) ^ (lfsr_state >> 1) ^
                    (lfsr_state >> 3) ^ (lfsr_state >> 4)) & 1ULL;
    lfsr_state = (lfsr_state >> 1) | (bit << 63);
    return lfsr_state;
}

uint32_t tage::compute_index(uint64_t pc, int component) const {
    if (component == 0) {
        return static_cast<uint32_t>((pc >> 2) & (cfg.base_table_size - 1));
    }
    int bank = component - 1;
    uint32_t mask = static_cast<uint32_t>(cfg.entries_per_table - 1);
    uint32_t p = static_cast<uint32_t>(pc >> 2);
    uint32_t idx = p ^ (p >> (9 - (bank % 8))) ^ idx_fh[bank].comp ^ (path_history & mask);
    return idx & mask;
}

uint16_t tage::compute_tag(uint64_t pc, int component) const {
    int bank = component - 1;
    uint32_t p = static_cast<uint32_t>(pc >> 2);
    uint32_t tag = p ^ tag_fh0[bank].comp ^ (tag_fh1[bank].comp << 1);
    return static_cast<uint16_t>(tag & ((1u << cfg.tag_width) - 1u));
}

void tage::periodic_reset() {
    uint8_t mask = reset_msb_phase ? 0x1 : 0x2;
    for (auto& table : tagged_tables) {
        for (auto& entry : table) {
            entry.u &= mask;
        }
    }
    reset_msb_phase = !reset_msb_phase;
}

bool tage::predict_branch(champsim::address ip) {
    uint64_t pc = ip.to<uint64_t>();
    last_predicted_ip = pc;

    // 1. Base bimodal prediction
    uint32_t base_idx = compute_index(pc, 0);
    bool base_pred = (bimodal_table[base_idx].ctr >= 2);

    // 2. Tagged table lookup (longest matching history wins)
    provider_comp = 0;
    alt_comp = 0;
    provider_idx = base_idx;
    alt_idx = base_idx;

    for (int comp = cfg.num_components - 1; comp >= 1; comp--) {
        uint32_t idx = compute_index(pc, comp);
        uint16_t tag = compute_tag(pc, comp);
        const auto& entry = tagged_tables[comp - 1][idx];
        if (entry.valid && entry.tag == tag) {
            if (provider_comp == 0) {
                provider_comp = comp;
                provider_idx = idx;
            } else {
                alt_comp = comp;
                alt_idx = idx;
                break;
            }
        }
    }

    if (provider_comp == 0) {
        provider_pred = base_pred;
        alt_pred = base_pred;
        final_pred = base_pred;
    } else {
        const auto& p_ent = tagged_tables[provider_comp - 1][provider_idx];
        provider_pred = (p_ent.ctr >= 0);
        alt_pred = (alt_comp == 0) ? base_pred : (tagged_tables[alt_comp - 1][alt_idx].ctr >= 0);

        bool newly_allocated = (p_ent.ctr == 0 || p_ent.ctr == -1);
        final_pred = (newly_allocated && use_alt_on_na >= 0) ? alt_pred : provider_pred;
    }

    return final_pred;
}

void tage::last_branch_result(champsim::address ip, champsim::address branch_target,
                              bool taken, uint8_t branch_type) {
    (void)branch_target;
    if (branch_type != BRANCH_CONDITIONAL) {
        return;
    }

    uint64_t pc = ip.to<uint64_t>();
    if (pc != last_predicted_ip) {
        state_mismatches++;
        predict_branch(ip);
    }

    predictions++;
    if (provider_comp == 0)
        base_used++;
    else
        tag_hits++;

    uint32_t base_idx = compute_index(pc, 0);

    // 1. Update provider / base counters using pre-update prediction values
    if (provider_comp > 0) {
        auto& p_ent = tagged_tables[provider_comp - 1][provider_idx];
        bool newly_allocated = (p_ent.ctr == 0 || p_ent.ctr == -1);

        if (newly_allocated && provider_pred != alt_pred) {
            use_alt_on_na = sat_update(use_alt_on_na, (alt_pred == taken), -8, 7);
        }

        if (provider_pred != alt_pred) {
            if (provider_pred == taken && p_ent.u < 3)
                p_ent.u++;
            else if (provider_pred != taken && p_ent.u > 0)
                p_ent.u--;
        }

        p_ent.ctr = sat_update(p_ent.ctr, taken, -4, 3);
    } else {
        if (taken && bimodal_table[base_idx].ctr < 3)
            bimodal_table[base_idx].ctr++;
        else if (!taken && bimodal_table[base_idx].ctr > 0)
            bimodal_table[base_idx].ctr--;
    }

    // 2. Allocate in a longer-history table on misprediction (including base misses)
    if (final_pred != taken && provider_comp < cfg.num_components - 1) {
        bool allocated = false;
        for (int comp = provider_comp + 1; comp < cfg.num_components; comp++) {
            uint32_t idx = compute_index(pc, comp);
            auto& cand = tagged_tables[comp - 1][idx];
            if (!cand.valid || cand.u == 0) {
                if (comp < cfg.num_components - 1 && (lfsr() % 3 == 0))
                    continue;
                cand.valid = true;
                cand.tag = compute_tag(pc, comp);
                cand.ctr = taken ? 0 : -1;
                cand.u = 0;
                allocations++;
                allocated = true;
                break;
            }
        }

        if (!allocated) {
            for (int comp = provider_comp + 1; comp < cfg.num_components; comp++) {
                uint32_t idx = compute_index(pc, comp);
                if (tagged_tables[comp - 1][idx].u > 0)
                    tagged_tables[comp - 1][idx].u--;
            }
        }
    }

    // 3. Periodic graceful reset of usefulness bits (every 256K conditional branches)
    if (++reset_counter >= 262144) {
        periodic_reset();
        reset_counter = 0;
    }

    // 4. Update global, folded, and path histories (PC bits in path history)
    global_history <<= 1;
    global_history[0] = taken;
    for (int i = 0; i < cfg.num_components - 1; i++) {
        idx_fh[i].update(global_history);
        tag_fh0[i].update(global_history);
        tag_fh1[i].update(global_history);
    }

    path_history = ((path_history << 1) | static_cast<uint32_t>((pc >> 2) & 1ULL)) & 0xFFFFu;
}

void tage::print_config() const {
    std::cout << "\n=== TAGE Predictor Configuration ===" << std::endl;
    std::cout << "Number of components: " << cfg.num_components << std::endl;
    std::cout << "Base table size: " << cfg.base_table_size << std::endl;
    std::cout << "Entries per tagged table: " << cfg.entries_per_table << std::endl;
    std::cout << "Tag width: " << cfg.tag_width << " bits" << std::endl;
    std::cout << "Alpha: " << cfg.alpha << std::endl;
    std::cout << "L1: " << cfg.L1 << std::endl;
    std::cout << "Max history: " << cfg.max_history << std::endl;
    std::cout << "History lengths: ";
    for (size_t i = 1; i < history_lengths.size(); i++) {
        std::cout << history_lengths[i] << (i + 1 < history_lengths.size() ? ", " : "\n");
    }
    std::cout << "=====================================" << std::endl;
}

void tage::print_stats() const {
    std::cout << "\n=== TAGE Predictor Statistics ===" << std::endl;
    std::cout << "Total predictions: " << predictions << std::endl;
    if (predictions > 0) {
        std::cout << std::fixed << std::setprecision(2);
        std::cout << "Tag hits:  " << tag_hits << " ("
                  << (100.0 * static_cast<double>(tag_hits) / static_cast<double>(predictions)) << "%)" << std::endl;
        std::cout << "Base used: " << base_used << " ("
                  << (100.0 * static_cast<double>(base_used) / static_cast<double>(predictions)) << "%)" << std::endl;
    }
    std::cout << "Allocations: " << allocations << std::endl;
    std::cout << "State mismatches: " << state_mismatches << std::endl;
    std::cout << "====================================" << std::endl;
}
