#include "tests/support.hpp"

#include <unistd.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>

#include "delivery/output.hpp"
#include "review/amendment.hpp"
#include "review/digest.hpp"
#include "review/engine.hpp"
#include "review/output.hpp"
#include "review/registry.hpp"

namespace {
using namespace test;
namespace fs = std::filesystem;

const std::string plan_text = R"(tracer-plan 1
step 200000
node intake
node mix
node drain
pipe feedline intake mix 4 4 4 0
pipe tail mix drain 4 4 4 0
supply source intake
supply make_up mix
supply backflush drain
outlet product drain
outlet vent mix
outlet return intake
period forward 3000000
flow feedline 1000
flow tail 1200
terminal source 1000 6
terminal make_up 200 1
terminal backflush 0 0
terminal product 1200
terminal vent 0
terminal return 0
end
period reverse 3000000
flow feedline -1000
flow tail -800
terminal source 0 6
terminal make_up 400 2
terminal backflush 800 0
terminal product 0
terminal vent 200
terminal return 1000
end
window forward_load product 200000 2900000 0.5 4
window reverse_load vent 3100000 5900000 0.5 4
)";

Plan bench() { return decode(plan_text); }

AmendmentSet set_of(std::vector<Amendment> reports) {
    AmendmentSet set;
    for (std::size_t i = 0; i < reports.size(); ++i) {
        set.by_id.emplace(reports[i].id, i);
        set.reports.push_back(std::move(reports[i]));
    }
    return set;
}

Amendment make_amendment(std::string id, double assay, Time earliest, Time latest,
                         Time received, std::string terminal = "make_up") {
    return {std::move(id), std::move(terminal), 0, assay, earliest, latest, received};
}

VoucherSet vouchers_from(const Plan& plan, const RunSummary& run) {
    std::ostringstream out;
    write_receipts(out, plan, run);
    std::istringstream in(out.str());
    return read_vouchers(in);
}

AmendmentSet parse_amendments(const std::string& text) {
    std::istringstream in(text);
    return read_amendments(in);
}

VoucherSet parse_voucher_text(const std::string& text) {
    std::istringstream in(text);
    return read_vouchers(in);
}

// The scheme carries a slope limiter, so it is not linear in concentration and
// a zero-field superposition run is not an exact oracle. The limiter-free
// exact statement is the conservation identity: because every replay keeps the
// same volumetric rates and changes only one boundary assay, the extra tracer
// injected must equal the extra tracer leaving every outlet plus the change in
// final pipe inventory.
long double total_supply_mass(const Plan& plan, const RunSummary& run) {
    long double mass = 0;
    for (const auto& frame : run.periods) {
        for (std::size_t i = 0; i < plan.ports.size(); ++i) {
            if (plan.ports[i].kind == PortKind::supply) {
                mass += frame.ports[i].total.mass;
            }
        }
    }
    return mass;
}

long double total_outlet_mass(const Plan& plan, const RunSummary& run) {
    long double mass = 0;
    for (const auto& frame : run.periods) {
        for (std::size_t i = 0; i < plan.ports.size(); ++i) {
            if (plan.ports[i].kind == PortKind::outlet) {
                mass += frame.ports[i].total.mass;
            }
        }
    }
    return mass;
}

long double total_inventory(const Plan& plan, const RunSummary& run) {
    long double mass = 0;
    for (const double amount : inventory(plan, run.field)) {
        mass += amount;
    }
    return mass;
}

void assert_conservation_identity(const Plan& plan, const RunSummary& baseline,
                                  const RunSummary& amended, long double analytic_injection,
                                  const std::string& label) {
    const long double supply_delta = total_supply_mass(plan, amended) - total_supply_mass(plan, baseline);
    const long double outlet_delta = total_outlet_mass(plan, amended) - total_outlet_mass(plan, baseline);
    const long double inventory_delta = total_inventory(plan, amended) - total_inventory(plan, baseline);
    close(static_cast<double>(supply_delta), static_cast<double>(analytic_injection),
          1e-9 * (std::abs(analytic_injection) + 1), label + " injected amount");
    close(static_cast<double>(outlet_delta + inventory_delta),
          static_cast<double>(supply_delta), 1e-9 * (std::abs(supply_delta) + 1),
          label + " conservation identity");
}

void digest_matches_known_vectors() {
    // NIST FIPS 180-4 examples.
    check(sha256_text("abc") ==
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
          "sha256 abc vector");
    check(sha256_text("") ==
          "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
          "sha256 empty vector");
    check(sha256_text("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1",
          "sha256 block-boundary vector");
}

void amendment_parsing_validates_contract() {
    const auto text = std::string("amendment-plan 1\n") +
        "amendment early make_up 3 500000 900000 6100000 # lab note\n"
        "amendment late make_up 4 4000000 4500000 6200000\n";
    auto set = parse_amendments(text);
    check(set.reports.size() == 2 && set.by_id.at("late") == 1, "two sourced reports indexed");
    check(set.reports[0].assay == 3 && set.reports[0].earliest_effective == 500000 &&
          set.reports[0].received_at == 6100000, "fields and comments parsed");
    rejects([&] { parse_amendments("amendment early make_up 3 0 1 2\n"); },
            "missing amendment-plan header");
    rejects([&] { parse_amendments("amendment-plan 1\n"
                                   "amendment early make_up 3 x 1 2\n"); },
            "invalid integer");
    rejects([&] { parse_amendments("amendment-plan 1\n"
                                   "amendment early make_up nan 0 1 2\n"); },
            "invalid number");
    rejects([&] { parse_amendments("amendment-plan 1\n"
                                   "amendment early make_up 1 0 1 2 extra\n"); },
            "unexpected extra field");
    rejects([&] { parse_amendments("amendment-plan 1\n"
                                   "amendment bad/name make_up 1 0 1 2\n"); },
            "invalid amendment identifier");
    rejects([&] { parse_amendments("amendment-plan 1\n"
                                   "amendment early make_up 1 0 1 2\n"
                                   "amendment early make_up 2 0 1 2\n"); },
            "duplicate amendment identifier");
    rejects([&] { parse_amendments("amendment-plan 1\n"); },
            "contains no reports");
    rejects([&] { parse_amendments("amendment-plan 2\n"
                                   "amendment early make_up 1 0 1 2\n"); },
            "version 1 header");
    rejects([&] { parse_amendments("amendment-plan 1\n"
                                   "window early make_up 1 0 1 2\n"); },
            "unexpected declaration");
}

void engine_validates_amendment_semantics_against_the_plan() {
    auto plan = bench();
    compile(plan);
    const auto vouchers = vouchers_from(plan, perform(plan));
    // Effective window ordered backwards.
    rejects([&] {
        conduct_review(plan, vouchers,
                       set_of({make_amendment("backwards", 3, 900000, 500000, 6100000)}));
    }, "inverted latest effective");
    // Effective window outside the plan calendar.
    rejects([&] {
        conduct_review(plan, vouchers,
                       set_of({make_amendment("future", 3, 6000000, 6100000, 6200000)}));
    }, "outside the plan calendar");
    // Negative arrival time.
    rejects([&] {
        conduct_review(plan, vouchers,
                       set_of({make_amendment("early_arrival", 3, 0, 100000, -2)}));
    }, "negative arrival");
    // Assay outside the supported concentration range.
    rejects([&] {
        conduct_review(plan, vouchers,
                       set_of({make_amendment("hot", -1, 0, 100000, 2)}));
    }, "assay outside");
    rejects([&] {
        conduct_review(plan, vouchers,
                       set_of({make_amendment("toohot", 2000000, 0, 100000, 2)}));
    }, "assay outside");
}

void vouchers_round_trip_through_receipts_contract() {
    auto plan = bench();
    compile(plan);
    const auto run = perform(plan);
    const auto vouchers = vouchers_from(plan, run);
    check(vouchers.rows.size() == 2 && vouchers.by_receipt.at("reverse_load") == 1,
          "both issued vouchers indexed");
    check(vouchers.rows[0].has_assay && vouchers.rows[0].decision == Decision::accepted,
          "positive-volume voucher carries an assay");
    auto no_volume_plan = plan;
    // return (port 5) is an outlet that draws nothing during the forward period.
    no_volume_plan.windows = {{"silent", 5, 0, 100000, 0, 0}};
    compile(no_volume_plan);
    const auto quiet = vouchers_from(no_volume_plan, perform(no_volume_plan));
    check(!quiet.rows[0].has_assay && quiet.rows[0].decision == Decision::no_volume,
          "blank assay column preserved for zero-volume voucher");
    rejects([&] { parse_voucher_text("receipt,wrong\n"); },
            "does not match receipts.csv contract");
    rejects([&] { parse_voucher_text(
        "receipt,outlet,start_us,end_us,volume_L,tracer_mg,assay_mg_per_L,minimum_L,"
        "maximum_mg_per_L,decision\nx,p,0,1,1,1,1,0,9,bogus\n"); }, "unknown voucher decision");
}

void baseline_rejects_vouchers_that_do_not_match_the_plan() {
    auto plan = bench();
    compile(plan);
    auto vouchers = vouchers_from(plan, perform(plan));
    replay_baseline(plan, vouchers);
    auto tampered = vouchers;
    tampered.rows[0].mass += 0.5;
    rejects([&] { replay_baseline(plan, tampered); }, "does not match the original plan replay");
    auto reclassified = vouchers;
    reclassified.rows[0].decision = Decision::exceeds;
    rejects([&] { replay_baseline(plan, reclassified); }, "does not match the original plan replay");
    auto renamed = vouchers;
    renamed.rows[1].receipt = "elsewhere";
    // The lookup index is keyed by receipt name; drop the stale entry so the
    // plan window can no longer be matched.
    renamed.by_receipt.erase("reverse_load");
    rejects([&] { replay_baseline(plan, renamed); }, "missing receipt");
    auto dropped = renamed;
    dropped.rows.pop_back();
    rejects([&] { replay_baseline(plan, dropped); }, "cover");
}

void early_report_has_one_legal_timeline_and_confirms_correction() {
    auto plan = bench();
    compile(plan);
    const auto baseline = perform(plan);
    const auto vouchers = vouchers_from(plan, baseline);
    // Arrives before the turnaround; make_up only delivers in [0, 3,000,000).
    auto amendments = set_of({make_amendment("early", 3, 500000, 900000, 6100000)});
    const auto periods = candidate_periods(plan, amendments.reports[0]);
    check(periods == std::vector<std::size_t>{0}, "early reading has one legal period");
    const auto outcome = conduct_review(plan, vouchers, amendments);
    check(outcome.reviews.size() == 1 && outcome.reviews[0].interpretations.size() == 1,
          "single conservation replay for an unambiguous report");
    const auto& review = outcome.reviews[0];
    check(review.replay_changed, "amended boundary changes tracer accounting");

    // make_up feeds 200 mL/s for the whole 3 s forward period; the assay moves
    // from 1 to 3 mg/L, so the analytic injection is 0.2 L/s * 3 s * 2 mg/L.
    const auto& amended = review.interpretations[0].run;
    assert_conservation_identity(plan, baseline, amended, 1.2L, "early amendment");

    // Forward-period tracer demonstrably reaches the forward delivery window.
    check(amended.receipts[0].delivered.mass > baseline.receipts[0].delivered.mass,
          "forward window receives amended material");
    // A single legal timeline means every changed voucher is corrected
    // unanimously; there is no alternative timeline that could stay equal.
    for (const auto& finding : review.findings) {
        if (finding.receipt == "forward_load") {
            check(finding.disposition == ReviewDisposition::needs_correction &&
                      finding.interpretation_decisions.size() == 1,
                  "unanimous changed timeline confirms correction");
        } else {
            check(finding.interpretation_decisions.size() == 1,
                  "reverse window has the same single interpretation");
        }
    }
}

void late_report_with_plan_assay_leaves_every_voucher_valid() {
    auto plan = bench();
    compile(plan);
    const auto vouchers = vouchers_from(plan, perform(plan));
    // Reverse regime make_up assay is already 2 mg/L.
    auto amendments = set_of({make_amendment("late", 2, 4000000, 4500000, 6200000)});
    check(candidate_periods(plan, amendments.reports[0]) == std::vector<std::size_t>{1},
          "late reading belongs to the reverse period");
    const auto outcome = conduct_review(plan, vouchers, amendments);
    check(!outcome.reviews[0].replay_changed, "same assay changes nothing");
    for (const auto& finding : outcome.reviews[0].findings) {
        check(finding.disposition == ReviewDisposition::still_valid &&
                  finding.voucher_decision == finding.corrected_decision,
              "late confirming report leaves vouchers valid");
    }
}

void report_straddling_switch_splits_into_two_legal_timelines() {
    auto plan = bench();
    compile(plan);
    const auto baseline = perform(plan);
    const auto vouchers = vouchers_from(plan, baseline);
    auto amendments = set_of({make_amendment("straddle", 5, 2700000, 3300000, 6300000)});
    const auto periods = candidate_periods(plan, amendments.reports[0]);
    check(periods == (std::vector<std::size_t>{0, 1}), "clock uncertainty spans the turnaround");

    const auto outcome = conduct_review(plan, vouchers, amendments);
    const auto& review = outcome.reviews[0];
    check(review.interpretations.size() == 2, "both legal timelines replayed");
    check(review.interpretations[0].period_name == "forward" &&
          review.interpretations[1].period_name == "reverse", "timelines labelled by period");

    const auto& forward_run = review.interpretations[0].run;
    const auto& reverse_run = review.interpretations[1].run;

    // Analytic injections: forward make_up 0.2 L/s * 3 s * (5-1), reverse
    // make_up 0.4 L/s * 3 s * (5-2).
    assert_conservation_identity(plan, baseline, forward_run, 2.4L, "straddle forward timeline");
    assert_conservation_identity(plan, baseline, reverse_run, 3.6L, "straddle reverse timeline");
    for (const auto& frame : forward_run.periods) {
        close(frame.conservation_residual, 0, 1e-12, "forward replay conserves mass");
    }
    for (const auto& frame : reverse_run.periods) {
        close(frame.conservation_residual, 0, 1e-12, "reverse replay conserves mass");
    }

    // Precision across the cut point: a reverse-regime injection cannot
    // contribute to a window that closed before that regime began (causality),
    // while a forward-regime injection clearly does. The separation is orders
    // of magnitude above numerical noise, not a marginal call.
    close(static_cast<double>(reverse_run.receipts[0].delivered.mass),
          static_cast<double>(baseline.receipts[0].delivered.mass), 1e-14,
          "reverse timeline leaves the already-closed forward receipt exact");
    const auto forward_change = forward_run.receipts[0].delivered.mass -
                                baseline.receipts[0].delivered.mass;
    check(forward_change > 0.05, "forward timeline charges the forward receipt distinctly");
    check(reverse_run.receipts[1].delivered.mass > baseline.receipts[1].delivered.mass + 0.4,
          "reverse timeline charges the reverse receipt distinctly");

    for (const auto& finding : review.findings) {
        check(finding.disposition == ReviewDisposition::inconclusive,
              "conflicting legal timelines cannot confirm a correction");
        check(finding.interpretation_decisions.size() == 2 &&
                  finding.interpretation_mass.size() == 2,
              "both timeline results retained for the receiver");
    }
}

void boundary_instants_belong_to_the_forward_period_only() {
    auto plan = bench();
    compile(plan);
    const auto vouchers = vouchers_from(plan, perform(plan));
    // A point exactly at the turnaround belongs to the reverse period under
    // the half-open rule, but make_up delivers in both so both remain legal
    // only when the uncertainty window actually overlaps both.
    auto tight = set_of({make_amendment("point", 3, 2999999, 2999999, 6300000)});
    check(candidate_periods(plan, tight.reports[0]) == std::vector<std::size_t>{0},
          "last forward microsecond stays forward");
    auto at_switch = set_of({make_amendment("point", 3, 3000000, 3000000, 6300000)});
    check(candidate_periods(plan, at_switch.reports[0]) == std::vector<std::size_t>{1},
          "switch instant belongs to the next period");
    auto outcome = conduct_review(plan, vouchers, tight);
    check(outcome.reviews[0].findings[0].disposition ==
              ReviewDisposition::needs_correction,
          "unambiguous instant still produces an adjudicated finding");
    // backflush only delivers during the reverse regime; a reading known to
    // predate the turnaround cannot describe any material it supplied.
    auto idle = set_of({make_amendment("idle", 3, 0, 100000, 6300000, "backflush")});
    rejects([&] { conduct_review(plan, vouchers, idle); }, "delivers nothing");
    auto unknown = set_of({make_amendment("lost", 3, 0, 100000, 6300000, "ghost")});
    rejects([&] { conduct_review(plan, vouchers, unknown); }, "unknown supply terminal");
    auto outlet = set_of({make_amendment("wrong", 3, 0, 100000, 6300000, "product")});
    rejects([&] { conduct_review(plan, vouchers, outlet); }, "must name a supply terminal");
}

void large_amendment_can_flip_a_voucher_decision_unanimously() {
    auto plan = bench();
    compile(plan);
    const auto baseline = perform(plan);
    check(baseline.receipts[0].decision == Decision::accepted, "fixture starts inside the limit");
    const auto vouchers = vouchers_from(plan, baseline);
    // A high assay known to predate the turnaround has exactly one legal
    // timeline; the corrected concentration must push the receipt over its
    // maximum and flip the issued decision.
    auto amendments = set_of({make_amendment("hot", 1000000, 100000, 900000, 6100000)});
    check(candidate_periods(plan, amendments.reports[0]) == std::vector<std::size_t>{0},
          "hot reading has one legal period");
    const auto outcome = conduct_review(plan, vouchers, amendments);
    const auto& findings = outcome.reviews[0].findings;
    const auto& forward = *std::find_if(findings.begin(), findings.end(),
        [](const VoucherFinding& f) { return f.receipt == "forward_load"; });
    check(forward.disposition == ReviewDisposition::needs_correction,
          "unanimous single timeline confirms the correction");
    check(forward.voucher_decision == Decision::accepted &&
              forward.corrected_decision == Decision::exceeds,
          "correction flips accepted to above_limit");
    check(forward.has_corrected_assay &&
              forward.corrected_assay > plan.windows[0].maximum_assay,
          "corrected assay is published and breaches the window maximum");
}

void conflicting_timeline_decisions_remain_inconclusive_even_over_the_limit() {
    auto plan = bench();
    compile(plan);
    const auto vouchers = vouchers_from(plan, perform(plan));
    // The uncertainty straddles the turnaround. At this concentration the
    // forward interpretation pushes forward_load above its maximum while the
    // reverse interpretation leaves it accepted, so the two legal timelines do
    // not reach the same conclusion and no correction may be confirmed.
    auto amendments = set_of({make_amendment("split", 500, 2700000, 3300000, 6300000)});
    const auto outcome = conduct_review(plan, vouchers, amendments);
    const auto& findings = outcome.reviews[0].findings;
    const auto& forward = *std::find_if(findings.begin(), findings.end(),
        [](const VoucherFinding& f) { return f.receipt == "forward_load"; });
    check(forward.interpretation_decisions.size() == 2 &&
              forward.interpretation_decisions[0] != forward.interpretation_decisions[1],
          "the two legal timelines reach different voucher decisions");
    check(forward.disposition == ReviewDisposition::inconclusive,
          "disagreeing decisions cannot confirm a correction");
    check(forward.corrected_decision == forward.voucher_decision,
          "the issued voucher stays operative while evidence is inconclusive");
}

void registry_repeats_and_rejects_reused_identifiers() {
    auto plan = bench();
    compile(plan);
    Amendment sample = make_amendment("rep", 3, 500000, 900000, 6100000);
    sample.port = 1;
    const auto fingerprint = amendment_fingerprint(plan, sample);
    const fs::path dir = fs::temp_directory_path() / ("handoff-registry-" +
                                                       std::to_string(::getpid()));
    fs::remove_all(dir);
    {
        auto registry = ReviewRegistry::open(dir);
        check(!registry.check("rep", fingerprint).has_value(), "unknown identifier accepted");
        RegistryEntry entry{"rep", fingerprint, "bundle-1", sample.received_at, 12345};
        registry.record(entry);
        registry.flush();
    }
    {
        auto registry = ReviewRegistry::open(dir);
        const auto cached = registry.check("rep", fingerprint);
        check(cached.has_value() && cached->identical && cached->entry.bundle == "bundle-1",
              "identical repeat resolves to the prior conclusion");
        const auto conflict = registry.check("rep", fingerprint.substr(1) + "0");
        check(conflict.has_value() && !conflict->identical,
              "same identifier with new content is detectable");
        rejects([&] {
            registry.record({"rep", fingerprint, "bundle-2", 1, 2});
        }, "already registered");
    }
    fs::remove_all(dir);
}

void review_bundle_keeps_original_evidence_and_publishes_findings() {
    auto plan = bench();
    compile(plan);
    const fs::path work = fs::temp_directory_path() / ("handoff-review-" +
                                                        std::to_string(::getpid()));
    fs::remove_all(work);
    fs::create_directories(work);
    const fs::path plan_path = work / "review.plan";
    std::ofstream(plan_path) << plan_text;
    const auto loaded = load_plan(plan_path);
    const auto vouchers = vouchers_from(loaded, perform(loaded));
    const fs::path voucher_path = work / "vouchers.csv";
    {
        std::ofstream out(voucher_path);
        write_receipts(out, loaded, perform(loaded));
    }
    const fs::path amendment_path = work / "amendments.txt";
    {
        std::ofstream amendment_file(amendment_path);
        amendment_file << "amendment-plan 1\n"
                          "amendment early make_up 3 500000 900000 6100000\n"
                          "amendment late make_up 2 4000000 4500000 6200000\n"
                          "amendment straddle make_up 5 2700000 3300000 6300000\n";
    }
    const auto amendments = load_amendments(amendment_path);
    auto registry = ReviewRegistry::open(work / "registry");
    const auto outcome = conduct_review(loaded, vouchers, amendments);
    const fs::path bundle = work / "bundle";
    export_review(bundle, loaded, vouchers, voucher_path, registry, outcome);

    for (const char* name : {"review-summary.csv", "review-interpretations.csv",
                             "baseline/receipts.csv", "baseline/inventory.csv",
                             "baseline/terminals.csv", "baseline/junctions.csv",
                             "baseline/field.csv", "baseline/issued-vouchers.csv",
                             "early-interpretation-forward.csv",
                             "late-interpretation-reverse.csv",
                             "straddle-interpretation-forward.csv",
                             "straddle-interpretation-reverse.csv"}) {
        check(fs::exists(bundle / name), std::string("bundle publishes ") + name);
    }
    check(fs::exists(work / "registry/registry.csv"), "registry filed next to bundles");
    std::ifstream summary_file(bundle / "review-summary.csv");
    std::string summary_text((std::istreambuf_iterator<char>(summary_file)),
                             std::istreambuf_iterator<char>());
    check(summary_text.find("early,make_up,") != std::string::npos &&
              summary_text.find("straddle,make_up,") != std::string::npos,
          "summary rows correspond to original amendment identifiers");
    check(summary_text.find(",forward_load,needs_correction,") != std::string::npos,
          "correction disposition rendered");
    check(summary_text.find(",forward_load,inconclusive,") != std::string::npos,
          "inconclusive disposition rendered");
    check(summary_text.find(",reverse_load,still_valid,") != std::string::npos,
          "still-valid disposition rendered");
    std::ifstream interpretations(bundle / "review-interpretations.csv");
    std::string interpretation_text((std::istreambuf_iterator<char>(interpretations)),
                                    std::istreambuf_iterator<char>());
    check(interpretation_text.find("straddle,0,forward,") != std::string::npos &&
              interpretation_text.find("straddle,1,reverse,") != std::string::npos,
          "both legal timelines shown with their periods");
    rejects([&] {
        export_review(bundle, loaded, vouchers, voucher_path, registry, outcome);
    }, "output already exists");
    fs::remove_all(work);
}

}

int main() {
    return test::suite([] {
        digest_matches_known_vectors();
        amendment_parsing_validates_contract();
        engine_validates_amendment_semantics_against_the_plan();
        vouchers_round_trip_through_receipts_contract();
        baseline_rejects_vouchers_that_do_not_match_the_plan();
        early_report_has_one_legal_timeline_and_confirms_correction();
        late_report_with_plan_assay_leaves_every_voucher_valid();
        report_straddling_switch_splits_into_two_legal_timelines();
        boundary_instants_belong_to_the_forward_period_only();
        large_amendment_can_flip_a_voucher_decision_unanimously();
        conflicting_timeline_decisions_remain_inconclusive_even_over_the_limit();
        registry_repeats_and_rejects_reused_identifiers();
        review_bundle_keeps_original_evidence_and_publishes_findings();
    });
}
