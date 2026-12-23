#include "idle.hpp"

#include <set>
#include <string_view>

namespace qilin {
using ppc::Insn;
using ppc::Op;
using ppc::Opnd;

namespace {
uint32_t bit(unsigned r) { return 1u << r; }

bool decrements_ctr(const Insn& in) { return !(in.rd() & 4); }  // BO bit 2 clear: CTR is decremented
}  // namespace

bool simple_effects(const Insn& in, RegEffects& e) {
    const ppc::Spec& s = ppc::spec(in.op);
    if (s.flags & (ppc::kBranch | ppc::kFloat | ppc::kPaired | ppc::kPrivileged | ppc::kCache | ppc::kSync)) return false;
    const std::string_view n = s.name;
    switch (in.op) {
        case Op::sc: case Op::tw: case Op::twi: case Op::mtspr: case Op::mfspr: case Op::mtcrf: case Op::mcrxr:
        case Op::lmw: case Op::stmw: case Op::lswi: case Op::lswx: case Op::stswi: case Op::stswx:
        case Op::eciwx: case Op::ecowx:
            return false;
        default: break;
    }
    // The carry chain reads XER: a value carried between passes.
    if (n.starts_with("adde") || n.starts_with("addze") || n.starts_with("addme") || n.starts_with("subfe") ||
        n.starts_with("subfze") || n.starts_with("subfme"))
        return false;
    const auto gpr = [&](Opnd o, unsigned& r) {
        switch (o) {
            case Opnd::rD: r = in.rd(); return true;
            case Opnd::rA: r = in.ra(); return true;
            case Opnd::rB: r = in.rb(); return true;
            case Opnd::rA0: case Opnd::d_rA0: r = in.ra(); return r != 0;
            default: return false;
        }
    };
    const bool store = s.flags & ppc::kStore;
    if (store && (in.ra() != 1 || n.ends_with("u") || n.ends_with("ux"))) return false;  // only into its own frame
    if ((store || (s.flags & ppc::kLoad)) && in.ra() == 1) {  // a stack slot: by displacement only
        if (s.operands[1] != Opnd::d_rA0) return false;
        (store ? e.stack_store : e.stack_load) = in.simm();
    }
    bool first = true;
    for (Opnd o : s.operands) {
        if (o == Opnd::none) break;
        unsigned r;
        const bool is_reg = gpr(o, r);
        if (is_reg) {
            if (first && !store && o != Opnd::rA0 && o != Opnd::d_rA0) e.writes |= bit(r);
            else e.reads |= bit(r);
        }
        first = false;
    }
    // rlwimi inserts into rA: its first operand is read as well as written (a loop carrying bits
    // in it from one pass to the next was taken for a poll and idled on every pass).
    if (n.starts_with("rlwimi")) e.reads |= bit(in.ra());
    // The condition register's fields.
    switch (in.op) {
        case Op::cmp: case Op::cmpi: case Op::cmpl: case Op::cmpli: e.cr_writes |= uint8_t(1u << in.crfd()); break;
        case Op::andi_rc: case Op::andis_rc: case Op::addic_rc: e.cr_writes |= 1u; break;
        case Op::mcrf:
            e.cr_writes |= uint8_t(1u << in.crfd());
            e.cr_reads |= uint8_t(1u << in.crfs());
            break;
        case Op::crand: case Op::crandc: case Op::creqv: case Op::crnand: case Op::crnor: case Op::cror: case Op::crorc:
        case Op::crxor:
            e.cr_writes |= uint8_t(1u << (in.rd() >> 2));
            // (Its own field is read too: one bit is set, the other three pass through.)
            e.cr_reads |= uint8_t(1u << (in.ra() >> 2) | 1u << (in.rb() >> 2) | 1u << (in.rd() >> 2));
            break;
        case Op::mfcr: e.cr_reads = 0xFF; break;
        default:
            if ((s.flags & ppc::kRc) && (in.word & 1)) e.cr_writes |= 1u;
            break;
    }
    if ((s.flags & ppc::kLoad) && (n.ends_with("u") || n.ends_with("ux"))) {  // update forms write the base
        e.reads |= bit(in.ra());
        e.writes |= bit(in.ra());
    }
    return true;
}

bool pure_function(uint32_t start, const FunctionInsns& insns, RegEffects& e, int depth) {
    if (depth > 3) return false;
    const auto code = insns(start);
    if (code.empty()) return false;
    const uint32_t lo = code.front().first, hi = code.back().first;
    // What is written on every path: only what comes before the first branch inside the callee (a
    // register set on one side of a forward branch, then read, was taken as always set, and the
    // caller's value it reads otherwise went unseen by poll_loop). The same for CR fields.
    uint32_t written = 0;
    uint8_t cr_written = 0;
    bool branched = false;
    // A branch's condition: the CR field it tests (BO bit 4 clear), read here.
    const auto tests_cr = [&](const Insn& in) {
        if (!(in.rd() & 0x10)) e.cr_reads |= uint8_t(1u << (in.ra() >> 2) & ~cr_written);
    };
    for (const auto& [a, in] : code) {
        RegEffects x;
        switch (in.op) {
            case Op::bclr:
                if (in.lk()) return false;
                tests_cr(in);
                branched = true;
                continue;
            case Op::b: case Op::bc: {
                if (in.lk() || (in.op == Op::bc && decrements_ctr(in))) return false;
                const uint32_t t = in.branch_target(a);
                if (in.op == Op::bc) tests_cr(in);
                if (t >= lo && t <= hi) {
                    branched = true;
                    continue;
                }
                if (in.op == Op::bc) return false;
                if (!pure_function(t, insns, x, depth + 1)) return false;  // a tail call
                break;
            }
            default:
                if (!simple_effects(in, x)) return false;
        }
        // (A slot off r1 is the caller's frame in a leaf without one of its own: poll_loop's carried
        // slots can't see it, so such a callee isn't pure.)
        if (x.stack_load != RegEffects::kNone || x.stack_store != RegEffects::kNone) return false;
        e.reads |= x.reads & ~written;
        e.cr_reads |= uint8_t(x.cr_reads & ~cr_written);
        e.writes |= x.writes;
        e.cr_writes |= x.cr_writes;
        if (!branched) written |= x.writes, cr_written |= x.cr_writes;
    }
    return true;
}

bool poll_loop(std::span<const std::pair<uint32_t, Insn>> insns, uint32_t target, uint32_t pc,
               const std::function<bool(uint32_t, RegEffects&)>& pure_call) {
    if (target > pc || pc - target > 64 * 4) return false;
    struct Step {
        uint32_t a;
        const Insn* in;
        RegEffects fx;
    };
    std::vector<Step> body;
    uint32_t expect = target, all_writes = 0;
    uint8_t all_cr_writes = 0;
    std::set<int32_t> slots_stored;
    bool reads_memory = false;
    for (const auto& [a, in] : insns) {
        if (a < target || a > pc) continue;
        if (a != expect) return false;  // not one straight run
        expect = a + 4;
        RegEffects x;
        switch (in.op) {
            case Op::bclr:
                if (in.lk()) return false;
                break;  // a return: leaves the loop
            case Op::b: case Op::bc: {
                if (in.op == Op::bc && decrements_ctr(in)) return false;
                if (in.lk()) {
                    if (!pure_call(in.branch_target(a), x)) return false;
                    reads_memory = true;
                    break;
                }
                const uint32_t t = in.branch_target(a);
                if (t <= a && t != target) return false;  // an inner loop
                if (in.op == Op::bc && !(in.rd() & 0x10)) x.cr_reads |= uint8_t(1u << (in.ra() >> 2));  // tests BI
                break;
            }
            default:
                if (!simple_effects(in, x)) return false;
                if (ppc::spec(in.op).flags & ppc::kLoad) reads_memory = true;
        }
        if (in.op == Op::bclr && !(in.rd() & 0x10)) x.cr_reads |= uint8_t(1u << (in.ra() >> 2));
        body.push_back({a, &in, x});
        all_writes |= x.writes;
        all_cr_writes |= x.cr_writes;
        if (x.stack_store != RegEffects::kNone) slots_stored.insert(x.stack_store);
    }
    if (expect != pc + 4 || !reads_memory) return false;

    // Nothing read in a pass may come from the pass before: what's defined on
    // every path from the loop's head to an instruction (registers and stack
    // slots), against what it reads. The body branches only forward, so one
    // walk in address order is the whole dataflow.
    struct Defined {
        bool reached = false;
        uint32_t regs = 0;
        uint8_t cr = 0;
        std::set<int32_t> slots;
    };
    std::vector<Defined> in_state(body.size());
    in_state[0].reached = true;
    const auto index = [&](uint32_t a) { return static_cast<size_t>((a - target) / 4); };
    const auto merge = [&](size_t i, const Defined& d) {
        Defined& s = in_state[i];
        if (!s.reached) {
            s = d;
            s.reached = true;
            return;
        }
        s.regs &= d.regs;
        s.cr &= d.cr;
        std::set<int32_t> both;
        for (int32_t k : s.slots)
            if (d.slots.contains(k)) both.insert(k);
        s.slots = std::move(both);
    };
    for (size_t i = 0; i < body.size(); ++i) {
        if (!in_state[i].reached) continue;
        const Step& st = body[i];
        Defined d = in_state[i];
        if (st.fx.reads & all_writes & ~d.regs) return false;
        if (st.fx.cr_reads & all_cr_writes & ~d.cr) return false;
        if (st.fx.stack_load != RegEffects::kNone && slots_stored.contains(st.fx.stack_load) && !d.slots.contains(st.fx.stack_load))
            return false;
        // A load overlapping a slot stored at another displacement (a halfword of a stored word): the
        // slots are known by displacement alone, so any such overlap is taken as carried.
        if (st.fx.stack_load != RegEffects::kNone && !slots_stored.contains(st.fx.stack_load))
            for (const int32_t stored : slots_stored)
                if (st.fx.stack_load > stored - 4 && st.fx.stack_load < stored + 4) return false;
        d.regs |= st.fx.writes;
        d.cr |= st.fx.cr_writes;
        if (st.fx.stack_store != RegEffects::kNone) d.slots.insert(st.fx.stack_store);
        const Insn& in = *st.in;
        bool falls_through = true;
        if ((in.op == Op::b || in.op == Op::bc) && !in.lk()) {
            const uint32_t t = in.branch_target(st.a);
            if (t > st.a && t <= pc) merge(index(t), d);  // forward, inside; others leave or go round
            if (in.op == Op::b) falls_through = false;
            if (in.op == Op::bc && (in.rd() & 0x14) == 0x14) falls_through = false;  // branch always
        } else if (in.op == Op::bclr && (in.rd() & 0x14) == 0x14) {
            falls_through = false;
        }
        if (falls_through && i + 1 < body.size()) merge(i + 1, d);
    }
    return true;
}

}  // namespace qilin
