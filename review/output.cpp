#include "review/output.hpp"

#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <stdexcept>

#include "delivery/output.hpp"
#include "delivery/staging.hpp"

namespace handoff {
namespace fs = std::filesystem;
namespace {

void numeric(std::ostream& out) {
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<long double>::max_digits10);
}

void write_file(const fs::path& path, const std::string& content) {
    std::ofstream out(path, std::ios::binary);
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out << content;
    out.close();
}

std::string render_summary(const Plan& plan, const ReviewOutcome& outcome) {
    std::ostringstream out;
    numeric(out);
    out << "amendment,source,assay_mg_per_L,earliest_effective_us,latest_effective_us,"
           "received_us,legal_interpretations,replay_changed,receipt,disposition,"
           "voucher_decision,corrected_decision,voucher_tracer_mg,corrected_tracer_mg,"
           "voucher_volume_L,corrected_volume_L,corrected_assay_mg_per_L\n";
    for (const auto& review : outcome.reviews) {
        for (const auto& finding : review.findings) {
            const auto& amendment = review.amendment;
            out << amendment.id << ',' << plan.ports[amendment.port].name << ','
                << amendment.assay << ',' << amendment.earliest_effective << ','
                << amendment.latest_effective << ',' << amendment.received_at << ','
                << review.interpretations.size() << ','
                << (review.replay_changed ? "changed" : "no_change") << ','
                << finding.receipt << ',' << review_disposition_name(finding.disposition) << ','
                << decision_name(finding.voucher_decision) << ','
                << decision_name(finding.corrected_decision) << ','
                << finding.voucher_mass << ',' << finding.corrected_mass << ','
                << finding.voucher_volume << ',' << finding.corrected_volume << ',';
            if (finding.has_corrected_assay) {
                out << finding.corrected_assay;
            }
            out << '\n';
        }
    }
    return out.str();
}

std::string render_interpretations(const Plan& plan, const ReviewOutcome& outcome) {
    std::ostringstream out;
    numeric(out);
    out << "amendment,interpretation,period,period_begin_us,period_end_us,receipt,"
           "decision,volume_L,tracer_mg,assay_mg_per_L,matches_voucher\n";
    for (const auto& review : outcome.reviews) {
        for (std::size_t i = 0; i < review.interpretations.size(); ++i) {
            const auto& interpretation = review.interpretations[i];
            for (std::size_t window = 0; window < plan.windows.size(); ++window) {
                const auto& receipt = interpretation.run.receipts[window];
                const auto& voucher = outcome.baseline.receipts[window];
                const bool matches = receipt.decision == voucher.decision &&
                    std::abs(receipt.delivered.mass - voucher.delivered.mass) <=
                        5e-10L * std::abs(voucher.delivered.mass) + 1e-10L;
                out << review.amendment.id << ',' << i << ',' << interpretation.period_name << ','
                    << interpretation.period_begin << ',' << interpretation.period_end << ','
                    << plan.windows[window].name << ',' << decision_name(receipt.decision) << ','
                    << receipt.delivered.volume << ',' << receipt.delivered.mass << ',';
                if (receipt.delivered.volume != 0) {
                    out << receipt.delivered.assay();
                }
                out << ',' << (matches ? "yes" : "no") << '\n';
            }
        }
    }
    return out.str();
}

std::string render_inventory(const Plan& plan, const AmendmentReview& review,
                             std::size_t interpretation) {
    std::ostringstream out;
    numeric(out);
    out << "period,start_us,end_us,steps,pipe,direction,before_mg,after_mg,in_mg,out_mg,"
           "pipe_residual_mg,network_residual_mg\n";
    const auto& run = review.interpretations.at(interpretation).run;
    for (std::size_t period = 0; period < plan.periods.size(); ++period) {
        const auto& frame = run.periods[period];
        for (std::size_t i = 0; i < plan.pipes.size(); ++i) {
            const auto& stock = frame.stocks[i];
            const auto rate = plan.periods[period].pipe_flows[i];
            const char* direction = rate > 0 ? "forward" : (rate == 0 ? "closed" : "reverse");
            out << plan.periods[period].name << ',' << frame.begin << ',' << frame.end << ','
                << frame.steps << ',' << plan.pipes[i].name << ',' << direction << ','
                << stock.before << ',' << stock.after << ',' << stock.incoming << ','
                << stock.outgoing << ',' << stock.residual() << ','
                << frame.conservation_residual << '\n';
        }
    }
    return out.str();
}

std::string render_terminals(const Plan& plan, const RunSummary& run) {
    std::ostringstream out;
    write_terminals(out, plan, run);
    return out.str();
}

}

void write_review_summary(std::ostream& out, const Plan& plan, const ReviewOutcome& outcome) {
    out << render_summary(plan, outcome);
}

void write_review_interpretations(std::ostream& out, const Plan& plan,
                                  const ReviewOutcome& outcome) {
    out << render_interpretations(plan, outcome);
}

void write_review_inventory(std::ostream& out, const Plan& plan,
                            const AmendmentReview& review, std::size_t interpretation) {
    out << render_inventory(plan, review, interpretation);
}

void export_review(const fs::path& path, const Plan& plan,
                   const VoucherSet& /*vouchers*/, const fs::path& voucher_file,
                   ReviewRegistry& registry, const ReviewOutcome& outcome) {
    Staging stage(path);
    const auto root = stage.path();

    // The receiver keeps the original outgoing-delivery evidence exactly as
    // published, alongside the vouchers that were submitted for review.
    const fs::path baseline_dir = root / "baseline";
    if (!fs::create_directory(baseline_dir)) {
        throw std::runtime_error("baseline directory collision in review bundle");
    }
    {
        std::ofstream out(baseline_dir / "receipts.csv", std::ios::binary);
        out.exceptions(std::ios::failbit | std::ios::badbit);
        write_receipts(out, plan, outcome.baseline);
    }
    {
        std::ofstream out(baseline_dir / "inventory.csv", std::ios::binary);
        out.exceptions(std::ios::failbit | std::ios::badbit);
        write_inventory(out, plan, outcome.baseline);
    }
    write_file(baseline_dir / "terminals.csv", render_terminals(plan, outcome.baseline));
    {
        std::ofstream out(baseline_dir / "junctions.csv", std::ios::binary);
        out.exceptions(std::ios::failbit | std::ios::badbit);
        write_junctions(out, plan, outcome.baseline);
    }
    {
        std::ofstream out(baseline_dir / "field.csv", std::ios::binary);
        out.exceptions(std::ios::failbit | std::ios::badbit);
        write_concentration(out, plan, outcome.baseline);
    }
    fs::copy_file(voucher_file, baseline_dir / "issued-vouchers.csv",
                  fs::copy_options::overwrite_existing);

    write_file(root / "review-summary.csv", render_summary(plan, outcome));
    write_file(root / "review-interpretations.csv", render_interpretations(plan, outcome));

    for (const auto& review : outcome.reviews) {
        for (std::size_t i = 0; i < review.interpretations.size(); ++i) {
            const auto name = review.amendment.id + "-interpretation-" +
                              review.interpretations[i].period_name + ".csv";
            write_file(root / name, render_inventory(plan, review, i));
        }
    }

    for (const auto& review : outcome.reviews) {
        RegistryEntry entry;
        entry.id = review.amendment.id;
        entry.fingerprint = review.fingerprint;
        entry.bundle = path.filename().string();
        entry.received_at = review.amendment.received_at;
        entry.logged_at = review_log_time();
        registry.record(entry);
    }
    registry.flush();

    stage.commit();
}

}
