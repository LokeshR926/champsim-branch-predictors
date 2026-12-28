#include "ltage.h"

#include <algorithm>
#include <iomanip>
#include <iostream>

int8_t ltage::sat_update(int8_t val, bool inc, int8_t min_v, int8_t max_v) {
    if (inc)
        return (val < max_v) ? static_cast<int8_t>(val + 1) : max_v;
    return (val > min_v) ? static_cast<int8_t>(val - 1) : min_v;
}

void ltage::initialize_predictor() {
    int num_tagged = cfg.num_components - 1;
    history_lengths.resize(cfg.num_components);
    history_lengths[0] = 0;

    for (int i = 1; i < cfg.num_components; i++) {
        history_lengths[i] = static_cast<int>(std::pow(cfg.alpha, i - 1) * cfg.L1 + 0.5);
        history_lengths[i] = std::clamp(history_lengths[i], 2, cfg.max_history);
    }

    tag_widths.resize(num_tagged);
    table_sizes.resize(num_tagged);
    tagged_tables.resize(num_tagged);
    idx_fh.resize(num_tagged);
    tag_fh0.resize(num_tagged);
    tag_fh1.resize(num_tagged);

    bimodal_table.assign(cfg.base_table_size, BimodalEntry{});

    for (int i = 0; i < num_tagged; i++) {
        tag_widths[i] = cfg.tag_widths[i];
        table_sizes[i] = cfg.table_sizes[i];
        int idx_bits = static_cast<int>(std::log2(table_sizes[i]));
        tagged_tables[i].assign(table_sizes[i], TaggedEntry{});
        idx_fh[i].init(history_lengths[i + 1], idx_bits);
        tag_fh0[i].init(history_lengths[i + 1], tag_widths[i]);
        tag_fh1[i].init(history_lengths[i + 1], tag_widths[i] - 1);
    }

    loop_num_sets = cfg.loop_table_size / cfg.loop_associativity;
    loop_table.assign(loop_num_sets, std::vector<LoopEntry>(cfg.loop_associativity, LoopEntry{}));

    global_history.reset();
    path_history = 0;
    use_alt_on_na_counter = 0;
    reset_counter = 0;
    reset_msb_phase = true;
    predictions = 0;
    tag_hits = 0;
    base_used = 0;
    allocations = 0;
    loop_predictions = 0;
    loop_correct = 0;
    loop_wrong = 0;
    state_mismatches = 0;

    print_config();
}

uint64_t ltage::lfsr() {
    uint64_t bit = ((lfsr_state >> 0) ^ (lfsr_state >> 1) ^
                    (lfsr_state >> 3) ^ (lfsr_state >> 4)) & 1ULL;
    lfsr_state = (lfsr_state >> 1) | (bit << 63);
    return lfsr_state;
}

uint32_t ltage::compute_index(uint64_t pc, int component) const {
    if (component == 0) {
        return static_cast<uint32_t>((pc >> 2) & (cfg.base_table_size - 1));
    }
    int bank = component - 1;
    uint32_t mask = static_cast<uint32_t>(table_sizes[bank] - 1);
    uint32_t p = static_cast<uint32_t>(pc >> 2);
    uint32_t idx = p ^ (p >> (9 - (bank % 8))) ^ idx_fh[bank].comp ^ (path_history & mask);
    return idx & mask;
}

uint16_t ltage::compute_tag(uint64_t pc, int component) const {
    int bank = component - 1;
    uint32_t p = static_cast<uint32_t>(pc >> 2);
    uint32_t tag = p ^ tag_fh0[bank].comp ^ (tag_fh1[bank].comp << 1);
    return static_cast<uint16_t>(tag & ((1u << tag_widths[bank]) - 1u));
}

uint32_t ltage::loop_set_idx(uint64_t pc) const {
    return static_cast<uint32_t>((pc >> 2) & (loop_num_sets - 1));
}

uint16_t ltage::loop_tag(uint64_t pc) const {
    return static_cast<uint16_t>((pc >> 8) & 0x3FFFu);
}

int ltage::find_loop_way(uint64_t pc, uint32_t set) const {
    uint16_t tag = loop_tag(pc);
    for (int way = 0; way < cfg.loop_associativity; way++) {
        if (loop_table[set][way].valid && loop_table[set][way].tag == tag) {
            return way;
        }
    }
    return -1;
}

void ltage::periodic_reset() {
    uint8_t mask = reset_msb_phase ? 0x1 : 0x2;
    for (auto& table : tagged_tables) {
        for (auto& entry : table) {
            entry.u &= mask;
        }
    }
    reset_msb_phase = !reset_msb_phase;
}

void ltage::update_loop(uint64_t pc, bool taken, bool mispred) {
    uint32_t set = loop_set_idx(pc);
    int way = (loop_hit_set == static_cast<int>(set)) ? loop_hit_way : find_loop_way(pc, set);

    if (way >= 0) {
        LoopEntry& e = loop_table[set][way];
        if (taken) {
            e.curr_iter++;
            if (e.curr_iter > 0x3FFFu) {
                e.curr_iter = 0;
                e.conf = 0;
            }
            if (loop_used) {
                if (loop_pred_val == taken) {
                    if (e.age < 255) e.age++;
                } else {
                    e.conf = 0;
                    e.past_iter = 0;
                    if (e.age > 0) e.age--;
                }
            }
        } else {
            // Loop exit candidate
            if (loop_used && loop_pred_val) {
                // Predicted taken while iterating, but exited early -> invalidate confidence
                e.conf = 0;
                if (e.curr_iter >= 2) {
                    e.past_iter = e.curr_iter;
                    e.conf = 1;
                } else {
                    e.past_iter = 0;
                }
                if (e.age > 0) e.age--;
            } else if (e.curr_iter >= 2) {
                if (e.past_iter == 0) {
                    e.past_iter = e.curr_iter;
                    e.conf = 1;
                } else if (e.past_iter == e.curr_iter) {
                    if (e.conf < cfg.loop_confidence_threshold) e.conf++;
                    if (e.age < 255) e.age++;
                } else {
                    e.past_iter = e.curr_iter;
                    e.conf = 0;
                    if (e.age > 0) e.age--;
                }
            } else {
                // Not a multi-iteration taken loop
                if (e.conf > 0) e.conf--;
            }
            e.curr_iter = 0;
        }
        return;
    }

    // Allocate a new loop entry only on TAGE misprediction to avoid thrashing
    if (!mispred) return;

    int victim = -1;
    uint8_t min_age = 255;
    for (int w = 0; w < cfg.loop_associativity; w++) {
        if (!loop_table[set][w].valid) {
            victim = w;
            break;
        }
        if (loop_table[set][w].age <= min_age) {
            min_age = loop_table[set][w].age;
            victim = w;
        }
    }

    if (victim >= 0 && (!loop_table[set][victim].valid || loop_table[set][victim].age == 0)) {
        LoopEntry& e = loop_table[set][victim];
        e.valid = true;
        e.tag = loop_tag(pc);
        e.past_iter = 0;
        e.curr_iter = taken ? 1 : 0;
        e.conf = 0;
        e.age = 16;
    } else if (victim >= 0 && loop_table[set][victim].age > 0) {
        loop_table[set][victim].age--;
    }
}

bool ltage::predict_branch(champsim::address ip) {
    uint64_t pc = ip.to<uint64_t>();
    last_predicted_ip = pc;

    // 1. Base bimodal prediction
    uint32_t base_idx = compute_index(pc, 0);
    bool base_pred = (bimodal_table[base_idx].ctr >= 2);

    // 2. Tagged TAGE lookup (longest matching history wins)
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
        tage_pred = base_pred;
    } else {
        const auto& p_ent = tagged_tables[provider_comp - 1][provider_idx];
        provider_pred = (p_ent.ctr >= 0);
        alt_pred = (alt_comp == 0) ? base_pred : (tagged_tables[alt_comp - 1][alt_idx].ctr >= 0);

        bool newly_allocated = (p_ent.ctr == 0 || p_ent.ctr == -1);
        tage_pred = (newly_allocated && use_alt_on_na_counter >= 0) ? alt_pred : provider_pred;
    }

    // 3. Loop predictor override when confident
    uint32_t lset = loop_set_idx(pc);
    loop_hit_set = static_cast<int>(lset);
    loop_hit_way = find_loop_way(pc, lset);
    loop_used = false;
    loop_pred_val = tage_pred;

    if (loop_hit_way >= 0) {
        const LoopEntry& e = loop_table[lset][loop_hit_way];
        if (e.conf >= cfg.loop_confidence_threshold && e.past_iter >= 2) {
            // Taken while iterating, not-taken on exit iteration
            loop_pred_val = (e.curr_iter < e.past_iter);
            loop_used = true;
        }
    }

    final_pred = loop_used ? loop_pred_val : tage_pred;
    return final_pred;
}

void ltage::last_branch_result(champsim::address ip, champsim::address branch_target,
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

    if (loop_used) {
        loop_predictions++;
        if (loop_pred_val == taken)
            loop_correct++;
        else
            loop_wrong++;
    }

    uint32_t base_idx = compute_index(pc, 0);

    // 1. Update Loop Predictor (single path, no double-increment, no recursion)
    bool tage_mispred = (tage_pred != taken);
    update_loop(pc, taken, tage_mispred);

    // 2. Update TAGE usefulness, USE_ALT_ON_NA, and provider/base counters
    if (provider_comp > 0) {
        auto& p_ent = tagged_tables[provider_comp - 1][provider_idx];
        bool newly_allocated = (p_ent.ctr == 0 || p_ent.ctr == -1);

        if (newly_allocated && provider_pred != alt_pred) {
            use_alt_on_na_counter = sat_update(use_alt_on_na_counter, (alt_pred == taken), -8, 7);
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

    // 3. Allocate on TAGE misprediction (including base misses) across all longer tables
    if (tage_mispred && provider_comp < cfg.num_components - 1) {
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

    // 4. Periodic graceful reset (every 512K conditional branches)
    if (++reset_counter >= 524288) {
        periodic_reset();
        reset_counter = 0;
    }

    // 5. Update global, folded, and path histories (PC bits in path history)
    global_history <<= 1;
    global_history[0] = taken;
    for (int i = 0; i < cfg.num_components - 1; i++) {
        idx_fh[i].update(global_history);
        tag_fh0[i].update(global_history);
        tag_fh1[i].update(global_history);
    }

    uint32_t path_mask = (1u << cfg.path_history_bits) - 1u;
    path_history = ((path_history << 1) | static_cast<uint32_t>((pc >> 2) & 1ULL)) & path_mask;
}

void ltage::print_config() const {
    std::cout << "\n=== L-TAGE Predictor Configuration ===" << std::endl;
    std::cout << "Number of TAGE components: " << cfg.num_components << std::endl;
    std::cout << "Base table size: " << cfg.base_table_size << std::endl;
    std::cout << "Alpha: " << cfg.alpha << std::endl;
    std::cout << "L1: " << cfg.L1 << std::endl;
    std::cout << "Max history: " << cfg.max_history << std::endl;
    std::cout << "History lengths: ";
    for (int i = 1; i < cfg.num_components; i++) {
        std::cout << history_lengths[i] << (i < cfg.num_components - 1 ? ", " : "\n");
    }
    std::cout << "Tag widths: ";
    for (int i = 0; i < cfg.num_components - 1; i++) {
        std::cout << tag_widths[i] << (i < cfg.num_components - 2 ? ", " : "\n");
    }
    std::cout << "Loop predictor: " << cfg.loop_table_size
              << " entries, " << cfg.loop_associativity << "-way" << std::endl;
    std::cout << "=====================================" << std::endl;
}

void ltage::print_stats() const {
    std::cout << "\n=== L-TAGE Predictor Statistics ===" << std::endl;
    std::cout << "Total predictions: " << predictions << std::endl;
    if (predictions > 0) {
        std::cout << std::fixed << std::setprecision(2);
        std::cout << "Tag hits:  " << tag_hits << " ("
                  << (100.0 * static_cast<double>(tag_hits) / static_cast<double>(predictions)) << "%)" << std::endl;
        std::cout << "Base used: " << base_used << " ("
                  << (100.0 * static_cast<double>(base_used) / static_cast<double>(predictions)) << "%)" << std::endl;
        std::cout << "Loop predictions: " << loop_predictions << " ("
                  << (100.0 * static_cast<double>(loop_predictions) / static_cast<double>(predictions)) << "%, "
                  << "Correct: " << loop_correct << ", Wrong: " << loop_wrong << ")" << std::endl;
    }
    std::cout << "Allocations: " << allocations << std::endl;
    std::cout << "USE_ALT_ON_NA: " << static_cast<int>(use_alt_on_na_counter) << std::endl;
    std::cout << "State mismatches: " << state_mismatches << std::endl;
    std::cout << "====================================" << std::endl;
}
