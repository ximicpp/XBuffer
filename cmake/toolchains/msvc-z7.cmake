# For the MSVC and clang-cl files here: debug information in the objects (/Z7), not in a PDB (/Zi). The program that
# writes a PDB does not run under wine.
foreach(lang C CXX)
    foreach(config DEBUG RELWITHDEBINFO)
        string(REPLACE "/Zi" "/Z7" CMAKE_${lang}_FLAGS_${config}_INIT "${CMAKE_${lang}_FLAGS_${config}_INIT}")
    endforeach()
endforeach()
