#include "delivery/output.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <locale>
#include <optional>
#include <stdexcept>
#include <string_view>

#include "review/amendment.hpp"
#include "review/digest.hpp"
#include "review/engine.hpp"
#include "review/output.hpp"
#include "review/registry.hpp"

namespace {
namespace fs = std::filesystem;

constexpr std::string_view usage =
    "Usage: tracer-handoff PLAN OUTPUT [--peak-rss]\n"
    "       tracer-handoff PLAN --check\n"
    "       tracer-handoff review PLAN VOUCHERS AMENDMENTS REGISTRY_DIR OUTPUT\n";

struct Arguments {
    fs::path plan;
    fs::path destination;
    bool check_only{};
    bool memory{};
};

struct ReviewArguments {
    fs::path plan;
    fs::path vouchers;
    fs::path amendments;
    fs::path registry_dir;
    fs::path destination;
};

Arguments parse(int argc, char** argv) {
    if (argc < 3 || argc > 4 || !*argv[2]) {
        throw std::invalid_argument("supply a plan and an output directory or --check");
    }
    if (std::string_view(argv[2]) == "--check" && argc == 3) {
        return {argv[1], {}, true, false};
    }
    if (std::string_view(argv[2]).substr(0, 2) == "--" ||
        (argc == 4 && std::string_view(argv[3]) != "--peak-rss")) {
        throw std::invalid_argument("unknown option");
    }
    return {argv[1], argv[2], false, argc == 4};
}

ReviewArguments parse_review(int argc, char** argv) {
    if (argc != 7) {
        throw std::invalid_argument("review requires PLAN VOUCHERS AMENDMENTS REGISTRY_DIR OUTPUT");
    }
    for (int i = 2; i <= 6; ++i) {
        if (!*argv[i] || std::string_view(argv[i]).substr(0, 2) == "--") {
            throw std::invalid_argument("review paths must name files or directories");
        }
    }
    return {argv[2], argv[3], argv[4], argv[5], argv[6]};
}

std::optional<std::size_t> memory_peak() {
    std::ifstream status("/proc/self/status");
    status.imbue(std::locale::classic());
    for (std::string field; std::getline(status, field);) {
        if (field.rfind("VmHWM:", 0) == 0) {
            const auto digits = field.find_first_of("0123456789");
            if (digits != std::string::npos && field.find("kB", digits) != std::string::npos) {
                return std::stoull(field.substr(digits));
            }
        }
    }
    return std::nullopt;
}

void display_plan(const handoff::Plan& plan) {
    std::cout << "cells=" << plan.cell_count() << " periods=" << plan.periods.size()
              << " windows=" << plan.windows.size() << " duration_us=" << plan.duration() << '\n';
    for (std::size_t i = 0; i < plan.periods.size(); ++i) {
        const auto& period = plan.periods[i];
        std::size_t forwards = 0, reversals = 0, closed = 0;
        for (const auto rate : period.pipe_flows) {
            if (rate == 0) {
                ++closed;
            } else if (rate < 0) {
                ++reversals;
            } else {
                ++forwards;
            }
        }
        std::cout << period.name << " max_step_us=" << period.max_step
                  << " end_us=" << plan.period_ends[i] << " forward=" << forwards
                  << " reverse=" << reversals << " closed=" << closed << '\n';
    }
    for (const auto& window : plan.windows) {
        std::cout << window.name << " scheduled_volume_L=" << handoff::planned_volume(plan, window)
                  << " minimum_L=" << window.minimum_volume << '\n';
    }
}

void display_run(const handoff::Plan& plan, const handoff::RunSummary& result, bool report_memory) {
    std::size_t accepted = 0;
    for (const auto& receipt : result.receipts) {
        if (receipt.decision == handoff::Decision::accepted) {
            ++accepted;
        }
    }
    std::cout << "cells=" << plan.cell_count() << " periods=" << result.periods.size()
              << " steps=" << result.steps << " accepted=" << accepted << '/'
              << result.receipts.size() << '\n';
    if (report_memory) {
        if (const auto peak = memory_peak()) {
            std::cout << "peak_rss_KiB=" << *peak << '\n';
        } else {
            throw std::runtime_error("Linux peak resident memory unavailable");
        }
    }
}

int execute(const Arguments& arguments) {
    const auto plan = handoff::load_plan(arguments.plan);
    if (arguments.check_only) {
        display_plan(plan);
        return 0;
    }
    const auto result = handoff::perform(plan);
    handoff::export_bundle(arguments.destination, plan, result);
    display_run(plan, result, arguments.memory);
    return 0;
}

int execute_review(const ReviewArguments& arguments) {
    const auto plan = handoff::load_plan(arguments.plan);
    const auto vouchers = handoff::load_vouchers(arguments.vouchers);
    auto amendments = handoff::load_amendments(arguments.amendments);

    auto registry = handoff::ReviewRegistry::open(arguments.registry_dir);
    // Fingerprint the substantive content of every submission before running
    // any replay so identifier reuse is rejected without spending compute and
    // without touching the output destination.
    for (const auto& amendment : amendments.reports) {
        auto resolved = amendment;
        resolved.port = handoff::resolve_port(plan, amendment);
        const auto fingerprint = handoff::amendment_fingerprint(plan, resolved);
        if (const auto cached = registry.check(amendment.id, fingerprint)) {
            if (!cached->identical) {
                throw std::runtime_error("amendment identifier " + amendment.id +
                                         " was already filed with different content");
            }
            std::cout << "amendment " << amendment.id
                      << " repeats a filed submission; prior bundle: "
                      << cached->entry.bundle << '\n';
            return 0;
        }
    }

    const auto outcome = handoff::conduct_review(plan, vouchers, amendments);
    handoff::export_review(arguments.destination, plan, vouchers, arguments.vouchers, registry,
                           outcome);

    std::size_t valid = 0, corrections = 0, inconclusive = 0;
    for (const auto& review : outcome.reviews) {
        for (const auto& finding : review.findings) {
            switch (finding.disposition) {
            case handoff::ReviewDisposition::still_valid: ++valid; break;
            case handoff::ReviewDisposition::needs_correction: ++corrections; break;
            case handoff::ReviewDisposition::inconclusive: ++inconclusive; break;
            }
        }
    }
    std::cout << "review amendments=" << outcome.reviews.size() << " still_valid=" << valid
              << " needs_correction=" << corrections << " inconclusive=" << inconclusive << '\n';
    return 0;
}

}

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        std::cout << usage;
        return 0;
    }
    try {
        if (argc >= 2 && std::string_view(argv[1]) == "review") {
            return execute_review(parse_review(argc, argv));
        }
        return execute(parse(argc, argv));
    } catch (const std::invalid_argument& error) {
        std::cerr << error.what() << '\n' << usage;
        return 2;
    } catch (const std::exception& error) {
        std::cerr << "tracer-handoff: " << error.what() << '\n';
        return 1;
    }
}
