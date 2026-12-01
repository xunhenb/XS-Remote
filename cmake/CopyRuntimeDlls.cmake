# 在 POST_BUILD 阶段把目标依赖的运行时 DLL 复制到输出目录。
# 由 CMakeLists.txt 通过 -DDESTINATION=... -DDLLS=a|b|... 调用。
# 使用 "|" 作为分隔符，避免 Windows 路径中的分号/空格被错误拆分。

if(NOT DEFINED DESTINATION)
    message(FATAL_ERROR "CopyRuntimeDlls.cmake: DESTINATION is required")
endif()

if(NOT DESTINATION STREQUAL "")
    file(MAKE_DIRECTORY "${DESTINATION}")
endif()

if(DEFINED DLLS AND NOT DLLS STREQUAL "")
    string(REPLACE "|" ";" _ra_dll_list "${DLLS}")
    foreach(_ra_dll IN LISTS _ra_dll_list)
        if(EXISTS "${_ra_dll}")
            execute_process(
                COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_ra_dll}" "${DESTINATION}"
                RESULT_VARIABLE _ra_copy_result
            )
            if(NOT _ra_copy_result EQUAL 0)
                message(WARNING "Failed to copy runtime DLL: ${_ra_dll}")
            endif()
        endif()
    endforeach()
endif()
