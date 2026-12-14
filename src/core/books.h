// Readers of our own for older Word files (.doc), rich text (.rtf) and FictionBook books (.fb2).
#pragma once
#include <string>
#include <vector>
#include "core/docs.h"

namespace books {
// data: the whole file
bool doc(const std::string& data, std::vector<docs::Part>& out, std::string& err);
std::string rtf(const std::string& data);
bool fb2(const std::string& data, std::vector<docs::Part>& out, std::string& title, std::string& err);
}
