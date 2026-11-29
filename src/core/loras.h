// LoRA adapters in MODEL\LORAs, listed in DATA\loras.csv: "file,enabled,weight"; the order of the lines is the
// order in which they are applied. .gguf files belong to the chat model, the others to the image model.
#pragma once
#include <string>
#include <vector>

struct Lora { std::string file; bool chat = false, enabled = false; double weight = 1.0; };

namespace loras {
std::string folder();                                  // MODEL\LORAs
std::vector<Lora> list();                              // the folder is read each time; new files come last, off
bool change(const std::string& file, bool enabled, double weight, bool& chat);
bool move(const std::string& file, int step, bool& chat);   // -1 earlier, +1 later, within its kind
std::vector<Lora> active(bool chat);                   // enabled ones of one kind, in order
}
