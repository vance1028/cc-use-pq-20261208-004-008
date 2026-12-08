cmake_minimum_required(VERSION 3.16)
if(NOT DEFINED PROGRAM OR NOT DEFINED SOURCE OR NOT DEFINED WORK)
    message(FATAL_ERROR "Specify PROGRAM, SOURCE and WORK")
endif()
file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")
set(plan "${SOURCE}/fixtures/review.plan")

# Publish the original delivery evidence and turn its receipts into the issued
# vouchers under review.
execute_process(COMMAND "${PROGRAM}" "${plan}" "${WORK}/original"
    RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT status EQUAL 0)
    message(FATAL_ERROR "baseline run failed: ${status}\n${out}\n${err}")
endif()
file(COPY "${WORK}/original/receipts.csv" DESTINATION "${WORK}")
file(RENAME "${WORK}/receipts.csv" "${WORK}/vouchers.csv")

file(WRITE "${WORK}/amendments.txt"
"amendment-plan 1\n"
"amendment early make_up 3 500000 900000 6100000\n"
"amendment late make_up 2 4000000 4500000 6200000\n"
"amendment straddle make_up 5 2700000 3300000 6300000\n")

set(registry "${WORK}/registry")
execute_process(COMMAND "${PROGRAM}" review "${plan}" "${WORK}/vouchers.csv"
    "${WORK}/amendments.txt" "${registry}" "${WORK}/decision-one"
    RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT status EQUAL 0 OR NOT out MATCHES "review amendments=3")
    message(FATAL_ERROR "first review failed: ${status}\n${out}\n${err}")
endif()

file(READ "${WORK}/decision-one/review-summary.csv" summary)
if(NOT summary MATCHES "early,make_up,3,500000,900000,6100000,1,changed,forward_load,needs_correction,")
    message(FATAL_ERROR "early report must confirm a correction on the forward receipt")
endif()
if(NOT summary MATCHES "early,[^\n]*reverse_load,needs_correction,")
    message(FATAL_ERROR "early report corrects the reverse receipt under its single legal timeline")
endif()
if(NOT summary MATCHES "late,make_up,2,4000000,4500000,6200000,1,no_change,")
    message(FATAL_ERROR "late report with the planned assay changes nothing")
endif()
if(NOT summary MATCHES "straddle,[^\n]*2,changed,forward_load,inconclusive,")
    message(FATAL_ERROR "straddling report must be inconclusive while timelines disagree")
endif()
if(NOT summary MATCHES "straddle,[^\n]*reverse_load,inconclusive,")
    message(FATAL_ERROR "reverse receipt must also remain inconclusive under uncertainty")
endif()

file(READ "${WORK}/decision-one/review-interpretations.csv" interpretations)
if(NOT interpretations MATCHES "straddle,0,forward,0,3000000," OR
   NOT interpretations MATCHES "straddle,1,reverse,3000000,6000000,")
    message(FATAL_ERROR "both legal timelines must be shown with their inventory windows")
endif()

# The original outgoing records remain available inside the review bundle.
foreach(name receipts.csv inventory.csv terminals.csv junctions.csv field.csv issued-vouchers.csv)
    if(NOT EXISTS "${WORK}/decision-one/baseline/${name}")
        message(FATAL_ERROR "review bundle lost original evidence: ${name}")
    endif()
endforeach()

# Repeating the identical submission looks the prior conclusion up instead of
# publishing a second bundle.
execute_process(COMMAND "${PROGRAM}" review "${plan}" "${WORK}/vouchers.csv"
    "${WORK}/amendments.txt" "${registry}" "${WORK}/decision-two"
    RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT status EQUAL 0 OR NOT out MATCHES "repeats a filed submission")
    message(FATAL_ERROR "identical resubmission must return the cached conclusion: ${out} ${err}")
endif()
if(EXISTS "${WORK}/decision-two")
    message(FATAL_ERROR "cached repeat must not publish a new bundle")
endif()

# Reusing an identifier with different content is rejected, and no partial
# output may be left behind.
file(WRITE "${WORK}/tampered.txt"
"amendment-plan 1\n"
"amendment early make_up 9 500000 900000 6100000\n")
execute_process(COMMAND "${PROGRAM}" review "${plan}" "${WORK}/vouchers.csv"
    "${WORK}/tampered.txt" "${registry}" "${WORK}/decision-three"
    RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT status EQUAL 1 OR NOT err MATCHES "already filed with different content")
    message(FATAL_ERROR "identifier reuse with new content must be refused: ${status} ${err}")
endif()
if(EXISTS "${WORK}/decision-three" OR EXISTS "${WORK}/decision-three.incomplete")
    message(FATAL_ERROR "refused review must not leave output behind")
endif()

# Vouchers that contradict the plan cannot start a review.
file(READ "${WORK}/vouchers.csv" vouchers)
string(REPLACE "accepted" "above_limit" tampered_vouchers "${vouchers}")
file(WRITE "${WORK}/bad-vouchers.csv" "${tampered_vouchers}")
execute_process(COMMAND "${PROGRAM}" review "${plan}" "${WORK}/bad-vouchers.csv"
    "${WORK}/amendments.txt" "${WORK}/registry-two" "${WORK}/decision-four"
    RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT status EQUAL 1 OR NOT err MATCHES "does not match the original plan replay")
    message(FATAL_ERROR "vouchers contradicting the plan must be rejected: ${status} ${err}")
endif()

# A report naming a terminal that is idle in every legal period is rejected.
file(WRITE "${WORK}/idle.txt"
"amendment-plan 1\n"
"amendment wrong backflush 3 0 100000 6100000\n")
execute_process(COMMAND "${PROGRAM}" review "${plan}" "${WORK}/vouchers.csv"
    "${WORK}/idle.txt" "${WORK}/registry-three" "${WORK}/decision-five"
    RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT status EQUAL 1 OR NOT err MATCHES "delivers nothing")
    message(FATAL_ERROR "amendment to an idle supply period must be rejected: ${status} ${err}")
endif()
