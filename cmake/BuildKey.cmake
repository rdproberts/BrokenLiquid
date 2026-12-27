# Writes ${OUT}: a number that is another one whenever a source file that has a part in building models and their views
# changes, or one of our changes to the modelling library. What a part file keeps of its features' results counts only for the number it was made with
# (src/doc/StoredBuild.h).
file(GLOB sources LIST_DIRECTORIES false ${DIR}/kernel/*.cpp ${DIR}/kernel/*.h ${DIR}/doc/*.cpp ${DIR}/doc/*.h
     ${DIR}/sketch/*.cpp ${DIR}/sketch/*.h ${DIR}/core/Expression.*
     ${DIR}/drawing/Projection.* ${DIR}/drawing/Curves.* ${DIR}/../cmake/ports/opencascade/*)
list(SORT sources)
set(all "")
foreach(source IN LISTS sources)
    file(SHA256 ${source} one)
    string(APPEND all ${one})
endforeach()
string(SHA256 key "${all}")
file(WRITE ${OUT} "namespace bl::doc {\nextern const char* const kBuildKey;\nconst char* const kBuildKey = \"${key}\";\n} // namespace bl::doc\n")
