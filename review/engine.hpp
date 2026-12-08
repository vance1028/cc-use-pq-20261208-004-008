#pragma once
#include "operation/run.hpp"
#include "review/amendment.hpp"

namespace handoff {

// One legal clock interpretation of an amendment: the period the meter
// reading may belong to, together with the full conservation replay obtained
// by applying the reading only to that period's supply boundary.
struct Interpretation {
    std::size_t period{};
    std::string period_name;
    Time period_begin{};
    Time period_end{};
    RunSummary run;
};

struct VoucherFinding {
    std::size_t window{};
    std::string receipt;
    ReviewDisposition disposition{};
    Decision voucher_decision{};
    Decision corrected_decision{};
    long double voucher_mass{};
    long double corrected_mass{};
    long double voucher_volume{};
    long double corrected_volume{};
    bool has_corrected_assay{};
    double corrected_assay{};
    // Per-interpretation view so the receiver can see the two legal timelines.
    std::vector<Decision> interpretation_decisions;
    std::vector<long double> interpretation_mass;
};

struct AmendmentReview {
    Amendment amendment;
    std::string fingerprint;
    bool replay_changed{};
    std::vector<Interpretation> interpretations;
    std::vector<VoucherFinding> findings;
};

struct ReviewOutcome {
    RunSummary baseline;
    std::vector<AmendmentReview> reviews;
};

// Resolve the named supply terminal to its plan port index. Throws when the
// name is unknown or does not identify a supply terminal.
std::size_t resolve_port(const Plan& plan, const Amendment& amendment);

// Resolve terminal names and validate the clock window against the plan
// calendar. A report whose window spans a turnaround produces one candidate
// period per legal side of the switch.
std::vector<std::size_t> candidate_periods(const Plan& plan, const Amendment& amendment);

// Replay the plan once with no amendments and prove the issued vouchers match
// the pre-amendment evidence. Throws when a voucher cannot be reconciled.
RunSummary replay_baseline(const Plan& plan, const VoucherSet& vouchers);

// Run every legal interpretation of every amendment and adjudicate each
// issued voucher. A correction is confirmed only when all legal timelines
// agree on the same new result; disagreeing timelines leave the evidence
// inconclusive.
ReviewOutcome conduct_review(const Plan& plan, const VoucherSet& vouchers,
                             const AmendmentSet& amendments);

}
