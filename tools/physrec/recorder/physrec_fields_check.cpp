// physrec_fields_check - the recorder's field lists parse (every line), with the columns the replayer compares.
//   physrec_fields_check <file.fields>...   exit 0 if all parse
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

#include "physrec_fields.h"

int main(int argc, char** argv)
{
    int failed = 0;
    for (int i = 1; i < argc; ++i) {
        std::ifstream in(argv[i], std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        physrec::FieldList list;
        std::string error;
        if (!in || !physrec::parse_fields(text.str(), &list, &error)) {
            std::printf("%s: FAIL %s\n", argv[i], error.c_str());
            ++failed;
            continue;
        }
        size_t columns = 0;
        for (const physrec::Field& field : list.fields) {
            columns += physrec::columns_of(field).size();
        }
        std::printf("%s: ok - %zu bases, %zu fields (%zu columns), %zu dumps\n", argv[i], list.bases.size(),
                    list.fields.size(), columns, list.dumps.size());
    }
    return failed == 0 ? 0 : 1;
}
