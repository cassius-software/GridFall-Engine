# CI gate: run the scripted Rainline scenario, then re-simulate its command log
# at 20/60/144 presentation frame rates and require an identical state hash.
execute_process(COMMAND ${RUNTIME} --demo --trace ${WORKDIR}/ci_trace.json --log ${WORKDIR}/ci.cmdlog
                WORKING_DIRECTORY ${WORKDIR}/.. RESULT_VARIABLE demo_rc OUTPUT_VARIABLE demo_out)
if(NOT demo_rc EQUAL 0)
    message(FATAL_ERROR "demo scenario failed (rc=${demo_rc})\n${demo_out}")
endif()
execute_process(COMMAND ${RUNTIME} --replay ${WORKDIR}/ci.cmdlog
                WORKING_DIRECTORY ${WORKDIR}/.. RESULT_VARIABLE replay_rc OUTPUT_VARIABLE replay_out)
if(NOT replay_rc EQUAL 0)
    message(FATAL_ERROR "determinism gate failed (rc=${replay_rc})\n${replay_out}")
endif()
message(STATUS "determinism gate: ${replay_out}")
