# Some Portuguese MSVC installations emit UTF-8 /showIncludes output while
# CMake's compiler probe decodes the prefix through the OEM code page. Ninja
# then fails to record header dependencies. Correct only that known prefix;
# other compiler languages and generators retain their detected behavior.
if(MSVC AND CMAKE_GENERATOR MATCHES "Ninja" AND
   CMAKE_CL_SHOWINCLUDES_PREFIX MATCHES "incluindo arquivo:")
    set(CMAKE_CL_SHOWINCLUDES_PREFIX "Observação: incluindo arquivo: ")
    set(CMAKE_C_CL_SHOWINCLUDES_PREFIX "${CMAKE_CL_SHOWINCLUDES_PREFIX}")
    set(CMAKE_CXX_CL_SHOWINCLUDES_PREFIX "${CMAKE_CL_SHOWINCLUDES_PREFIX}")
endif()

# Dependency migration revision 2: native backend objects depend on this file.
