// The text of a PDF file, page by page, read by the app itself. It follows the pages' drawing instructions and turns
// the letters back into text with the tables the file carries. Not read: password protected files, scanned pages
// (pictures of text) and fonts that say nothing about what their shapes mean.
#pragma once
#include <string>
#include <vector>

namespace pdf {

// unpacks deflate data (with or without a zlib header)
std::string unpack(const std::string& packed);
// data: the whole file. pages: UTF-8, one entry per page (empty for a page without text)
bool text(const std::string& data, std::vector<std::string>& pages, std::string& err);
}
