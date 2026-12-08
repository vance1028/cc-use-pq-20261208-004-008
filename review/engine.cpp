#include "review/engine.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace handoff {
namespace {

// Same residual scale used by the delivery ledger so review adjudications use
// the same numerical notion of equality as voucher publication.
bool same_amount(long double value, long double reference) {
    if (!std::isfinite(value) || !std::isfinite(reference)) {
        return false;
    }
    return std::abs(value - reference) <= 5e-10L * std::abs(reference) + 1e-10L;
}

void resolve_ports(const Plan& plan, AmendmentSet& amendments) {
    for (auto& amendment : amendments.reports) {
        amendment.port = resolve_port(plan, amendment);
        if (!(amendment.assay >= 0 && amendment.assay <= max_concentration)) {
            throw std::runtime_error("amendment " + amendment.id + " assay outside supported range");
        }
        if (amendment.earliest_effective < 0 ||
            amendment.latest_effective < amendment.earliest_effective) {
            throw std::runtime_error("amendment " + amendment.id +
                                     " has an inverted latest effective time window");
        }
        if (amendment.earliest_effective >= plan.duration()) {
            throw std::runtime_error("amendment " + amendment.id +
                                     " effective time window is outside the plan calendar");
        }
        if (amendment.received_at < 0) {
            throw std::runtime_error("amendment " + amendment.id + " has a negative arrival time");
        }
    }
}

}

std::size_t resolve_port(const Plan& plan, const Amendment& amendment) {
    const auto match = std::find_if(plan.ports.begin(), plan.ports.end(),
        [&](const Port& candidate) { return candidate.name == amendment.source; });
    if (match == plan.ports.end()) {
        throw std::runtime_error("amendment " + amendment.id +
                                 " names unknown supply terminal: " + amendment.source);
    }
    if (match->kind != PortKind::supply) {
        throw std::runtime_error("amendment " + amendment.id +
                                 " must name a supply terminal: " + amendment.source);
    }
    return static_cast<std::size_t>(match - plan.ports.begin());
}

std::vector<std::size_t> candidate_periods(const Plan& plan, const Amendment& amendment) {
    std::vector<std::size_t> candidates;
    const auto port = resolve_port(plan, amendment);
    Time begin = 0;
    for (std::size_t i = 0; i < plan.periods.size(); ++i) {
        const Time end = plan.period_ends[i];
        // Half-open [period_begin, period_end) overlap with the uncertainty
        // window. A reading exactly at a period boundary belongs to the next.
        const bool overlaps = amendment.earliest_effective < end &&
                              amendment.latest_effective >= begin;
        if (overlaps && plan.periods[i].port_flows[port].rate > 0) {
            candidates.push_back(i);
        }
        begin = end;
    }
    if (candidates.empty()) {
        throw std::runtime_error(
            "amendment " + amendment.id + " cannot describe material from " +
            plan.ports[port].name +
            ": the terminal delivers nothing during every legal effective period");
    }
    return candidates;
}

RunSummary replay_baseline(const Plan& plan, const VoucherSet& vouchers) {
    auto baseline = perform(plan);
    if (vouchers.rows.size() != plan.windows.size()) {
        throw std::runtime_error("issued vouchers cover " +
                                 std::to_string(vouchers.rows.size()) +
                                 " receipts but the plan defines " +
                                 std::to_string(plan.windows.size()));
    }
    for (std::size_t i = 0; i < plan.windows.size(); ++i) {
        const auto& window = plan.windows[i];
        const auto found = vouchers.by_receipt.find(window.name);
        if (found == vouchers.by_receipt.end()) {
            throw std::runtime_error("issued vouchers are missing receipt: " + window.name);
        }
        const auto& voucher = vouchers.rows[found->second];
        const auto& receipt = baseline.receipts[i];
        if (!same_amount(voucher.volume, receipt.delivered.volume) ||
            !same_amount(voucher.mass, receipt.delivered.mass) ||
            voucher.decision != receipt.decision ||
            voucher.has_assay != (receipt.delivered.volume != 0)) {
            throw std::runtime_error("issued voucher " + window.name +
                                     " does not match the original plan replay");
        }
        if (voucher.has_assay &&
            !same_amount(voucher.assay, receipt.delivered.assay())) {
            throw std::runtime_error("issued voucher " + window.name +
                                     " assay does not match the original plan replay");
        }
    }
    return baseline;
}

namespace {

Interpretation interpret(const Plan& plan, const Amendment& amendment, std::size_t period) {
    Plan amended = plan;
    amended.periods[period].port_flows[amendment.port].concentration = amendment.assay;
    // The calendar and all rates are unchanged; recompile only to re-validate
    // the edited boundary concentration.
    compile(amended);
    Interpretation result;
    result.period = period;
    result.period_name = plan.periods[period].name;
    result.period_begin = period == 0 ? 0 : plan.period_ends[period - 1];
    result.period_end = plan.period_ends[period];
    result.run = perform(amended);
    return result;
}

VoucherFinding adjudicate(const Plan& plan, const RunSummary& baseline,
                          const AmendmentReview& review, std::size_t window) {
    const auto& voucher_receipt = baseline.receipts[window];
    VoucherFinding finding;
    finding.window = window;
    finding.receipt = plan.windows[window].name;
    finding.voucher_decision = voucher_receipt.decision;
    finding.voucher_mass = voucher_receipt.delivered.mass;
    finding.voucher_volume = voucher_receipt.delivered.volume;

    // A correction is confirmed only when every legal timeline leaves the
    // voucher unchanged (still valid) or every timeline reaches the same new
    // result. Diverging timelines make the evidence inconclusive.
    bool every_matches_voucher = true;
    bool every_matches_first = true;
    const Receipt& first_receipt = review.interpretations.front().run.receipts[window];
    for (std::size_t i = 0; i < review.interpretations.size(); ++i) {
        const auto& receipt = review.interpretations[i].run.receipts[window];
        finding.interpretation_decisions.push_back(receipt.decision);
        finding.interpretation_mass.push_back(receipt.delivered.mass);
        const bool mass_equal = same_amount(receipt.delivered.mass, voucher_receipt.delivered.mass);
        const bool volume_equal =
            same_amount(receipt.delivered.volume, voucher_receipt.delivered.volume);
        if (!(mass_equal && volume_equal && receipt.decision == voucher_receipt.decision)) {
            every_matches_voucher = false;
        }
        if (receipt.decision != first_receipt.decision ||
            !same_amount(receipt.delivered.mass, first_receipt.delivered.mass) ||
            !same_amount(receipt.delivered.volume, first_receipt.delivered.volume)) {
            every_matches_first = false;
        }
    }

    auto fill = [&](const Receipt& receipt) {
        finding.corrected_decision = receipt.decision;
        finding.corrected_mass = receipt.delivered.mass;
        finding.corrected_volume = receipt.delivered.volume;
        if (receipt.delivered.volume != 0) {
            finding.has_corrected_assay = true;
            finding.corrected_assay = receipt.delivered.assay();
        }
    };

    if (every_matches_voucher) {
        finding.disposition = ReviewDisposition::still_valid;
        fill(voucher_receipt);
        return finding;
    }
    if (every_matches_first) {
        finding.disposition = ReviewDisposition::needs_correction;
        fill(first_receipt);
        return finding;
    }
    finding.disposition = ReviewDisposition::inconclusive;
    // No correction can be confirmed; retain the issued voucher as the
    // operative figure while both timeline results stay attached above.
    fill(voucher_receipt);
    return finding;
}

}

ReviewOutcome conduct_review(const Plan& plan, const VoucherSet& vouchers,
                             const AmendmentSet& incoming) {
    AmendmentSet amendments = incoming;
    resolve_ports(plan, amendments);
    ReviewOutcome outcome;
    outcome.baseline = replay_baseline(plan, vouchers);
    outcome.reviews.reserve(amendments.reports.size());
    for (const auto& amendment : amendments.reports) {
        AmendmentReview review;
        review.amendment = amendment;
        review.fingerprint = amendment_fingerprint(plan, amendment);
        const auto periods = candidate_periods(plan, amendment);
        review.interpretations.reserve(periods.size());
        for (const auto period : periods) {
            review.interpretations.push_back(interpret(plan, amendment, period));
        }
        review.replay_changed = std::any_of(review.interpretations.begin(),
            review.interpretations.end(), [&](const Interpretation& interpretation) {
                for (std::size_t window = 0; window < plan.windows.size(); ++window) {
                    if (!same_amount(interpretation.run.receipts[window].delivered.mass,
                                     outcome.baseline.receipts[window].delivered.mass)) {
                        return true;
                    }
                }
                return false;
            });
        review.findings.reserve(plan.windows.size());
        for (std::size_t window = 0; window < plan.windows.size(); ++window) {
            review.findings.push_back(adjudicate(plan, outcome.baseline, review, window));
        }
        outcome.reviews.push_back(std::move(review));
    }
    return outcome;
}

}
