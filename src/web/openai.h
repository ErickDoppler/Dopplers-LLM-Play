// The loaded model for other programs on this PC, spoken to the way OpenAI's service is: GET /v1/models and
// POST /v1/chat/completions (streaming, tools and pictures as data URLs). Off unless switched on, this PC only, and
// every request carries the key from Settings.
#pragma once
#include <string>
#include "web/tls.h"

namespace openai {
void answer(Stream& s, const std::string& method, const std::string& path, const std::string& body);
void refuse(Stream& s, int code, const std::string& why);
}
