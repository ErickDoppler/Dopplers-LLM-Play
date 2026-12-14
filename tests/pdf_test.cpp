// Prints the text the app reads from a PDF: cmake --build build --target pdf_test, then pdf_test file.pdf [out.txt]
#include "core/pdf.h"
#include <cstdio>
#include <fstream>
#include <sstream>

int main(int argc, char** argv) {
    if (argc < 2) { puts("pdf_test file.pdf [out.txt]"); return 2; }
    std::ifstream in(argv[1], std::ios::binary);
    std::ostringstream all;
    all << in.rdbuf();
    std::vector<std::string> pages;
    std::string err;
    if (!pdf::text(all.str(), pages, err)) { printf("error: %s\n", err.c_str()); return 1; }
    std::string out;
    for (size_t i = 0; i < pages.size(); i++) out += "--- page " + std::to_string(i + 1) + "\n" + pages[i] + "\n";
    if (argc > 2) std::ofstream(argv[2], std::ios::binary) << out; else fputs(out.c_str(), stdout);
    printf("pages: %zu, bytes of text: %zu\n", pages.size(), out.size());
    return 0;
}
