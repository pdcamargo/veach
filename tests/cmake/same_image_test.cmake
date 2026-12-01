# Two scripts must render byte-identical images (docs/specs/frames/spec.md, frames.AC8: a scene inside a far frame is
# the scene at the origin, bit for bit). Renders each like golden_test.cmake (shader validation off), then compares the
# files. Skips like a golden test when the GPU cannot run it, unless VEACH_REQUIRE_GPU=1. With MAX_MEAN (and IMGDIFF,
# veach-cli) the images need only agree within that mean FLIP: scenes that differ in float rounding (taa.AC4).
# ENV_B (VAR=value) sets one variable for the second run only: the same script rendered another way (rscale.AC5).
#   cmake -DLAB=... -DRHI=metal -DSCRIPT_A=... -DSCRIPT_B=... -DOUT=<prefix> [-DFRAMES=3] [-DIMGDIFF=... -DMAX_MEAN=x]
#         [-DMAX_P999=x] [-DMAX_OUTLIERS=n] [-DENV_B=VAR=value] [-DLAB_TIMEOUT=285] -P same_image_test.cmake
# Each lab run gets LAB_TIMEOUT seconds, under CTest's limit for the test (tests/CMakeLists.txt: at least 300 s, for a
# cold shader cache), so a hang ends here with a message.

if(NOT DEFINED LAB_TIMEOUT)
    set(LAB_TIMEOUT 285)
endif()
if(NOT DEFINED FRAMES)
    set(FRAMES 3)
endif()
set(ENV{MTL_SHADER_VALIDATION} 0)
foreach(which A B)
    set(env_prefix "")
    if(which STREQUAL "B" AND DEFINED ENV_B)
        set(env_prefix "${CMAKE_COMMAND}" -E env "${ENV_B}")
    endif()
    execute_process(
        COMMAND ${env_prefix} "${LAB}" --rhi ${RHI} --headless --frames ${FRAMES} --script "${SCRIPT_${which}}"
                --screenshot "${OUT}.${which}.png"
        TIMEOUT ${LAB_TIMEOUT}
        RESULT_VARIABLE render_result
        OUTPUT_VARIABLE render_output
        ERROR_VARIABLE render_output)
    if(render_output MATCHES "rhi\\.backend_unavailable")
        if("$ENV{VEACH_REQUIRE_GPU}" STREQUAL "1")
            message(FATAL_ERROR "VEACH_REQUIRE_GPU is set, but this GPU cannot run the test")
        endif()
        message("VEACH_GPU_UNAVAILABLE: skipped.")
        return()
    endif()
    if(NOT render_result EQUAL 0)
        message(FATAL_ERROR "rendering ${SCRIPT_${which}} failed (exit ${render_result}):\n${render_output}")
    endif()
endforeach()
if(DEFINED MAX_MEAN)
    set(limits --max-mean ${MAX_MEAN})
    if(DEFINED MAX_P999)
        list(APPEND limits --max-p999 ${MAX_P999})
    endif()
    if(DEFINED MAX_OUTLIERS)
        list(APPEND limits --max-outliers ${MAX_OUTLIERS})
    endif()
    execute_process(COMMAND "${IMGDIFF}" imgdiff "${OUT}.A.png" "${OUT}.B.png" ${limits}
                    RESULT_VARIABLE close OUTPUT_VARIABLE diff_output ERROR_VARIABLE diff_output)
    if(NOT close EQUAL 0)
        message(FATAL_ERROR "${SCRIPT_A} and ${SCRIPT_B} rendered different images (${OUT}.A.png, ${OUT}.B.png):\n"
                            "${diff_output}")
    endif()
    message("${SCRIPT_A} and ${SCRIPT_B}: ${diff_output}")
    return()
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -E compare_files "${OUT}.A.png" "${OUT}.B.png" RESULT_VARIABLE same)
if(NOT same EQUAL 0)
    message(FATAL_ERROR "${SCRIPT_A} and ${SCRIPT_B} rendered different images: ${OUT}.A.png, ${OUT}.B.png")
endif()
message("${SCRIPT_A} and ${SCRIPT_B}: byte-identical")
