// LoRA adapters in MODEL\LORAs, listed in DATA\loras.csv: "file,enabled,weight"; the order of the lines is the
// order in which they are applied. They are for the built-in image generator.
#pragma once
#include <string>
#include <vector>

struct Lora { std::string file; bool enabled = false; double weight = 1.0; };

namespace loras {
std::string folder();                                  // MODEL\LORAs
std::vector<Lora> list();                              // the folder is read each time; new files come last, off
bool change(const std::string& file, bool enabled, double weight);
bool move(const std::string& file, int step);          // -1 earlier, +1 later
std::vector<Lora> active();                            // enabled ones, in order
}
