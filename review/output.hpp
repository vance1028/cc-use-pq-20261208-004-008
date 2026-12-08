#pragma once
#include "review/engine.hpp"
#include "review/registry.hpp"

namespace handoff {

void write_review_summary(std::ostream& out, const Plan& plan, const ReviewOutcome& outcome);
void write_review_interpretations(std::ostream& out, const Plan& plan, const ReviewOutcome& outcome);
void write_review_inventory(std::ostream& out, const Plan& plan,
                            const AmendmentReview& review, std::size_t interpretation);

// Publishes a self-contained review bundle: the original delivery evidence is
// re-emitted verbatim under baseline/ together with the submitted vouchers,
// then every amendment's adjudications and legal timelines are written, and
// finally the registry index is updated inside the same publication window.
void export_review(const std::filesystem::path& path, const Plan& plan,
                   const VoucherSet& vouchers, const std::filesystem::path& voucher_file,
                   ReviewRegistry& registry, const ReviewOutcome& outcome);

}
