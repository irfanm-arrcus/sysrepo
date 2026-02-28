file(REMOVE_RECURSE
  "libsysrepo.pdb"
  "libsysrepo.so"
  "libsysrepo.so.8"
  "libsysrepo.so.8.4.6"
)

# Per-language clean rules from dependency scanning.
foreach(lang C)
  include(CMakeFiles/sysrepo.dir/cmake_clean_${lang}.cmake OPTIONAL)
endforeach()
