// The text of documents (plain text, web pages, Word, Excel, PowerPoint, OpenDocument and PDF) and a search over a folder of them: passages are ranked by the words they share with the question.
#pragma once
#include <atomic>
#include <string>
#include <vector>

namespace docs {
struct Part { std::string place, text; };          // place: "page 3", "slide 2", "sheet 1", a chapter, "" for a plain text
bool readable(const std::string& path);           // a kind that textOf reads
bool packed(const std::string& path);             // a document that is not plain text (needs textOf to be read)
bool textOf(const std::string& path, std::vector<Part>& out, std::string& err, std::string* title = nullptr);   // title: of a book
// the whole text in one piece, with the places as headings; at most "most" bytes of it (0: all)
bool plain(const std::string& path, std::string& out, std::string& err, size_t most = 0);
std::string lower(const std::string& utf8);       // lower case in any alphabet
std::vector<std::string> words(const std::string& utf8);
struct Found {
    std::string passages; int files = 0, unread = 0; std::string why;
    std::vector<std::pair<std::string, std::string>> hits;      // {name, place} of the passages, a file once
};
// files: full paths; names: how each one is called in the answer
Found search(const std::vector<std::string>& files, const std::vector<std::string>& names, const std::string& question,
             size_t most, const std::atomic<bool>& cancel);
}
