// Voice input: a recording is turned into text by whisper.cpp on the processor, so the graphics card stays with the
// language model. The engine (DATA\whisper) and the model (MODEL\whisper) are downloads of their own.
#pragma once
#include <string>

namespace voice {
bool ready();                                      // engine and model are there
// wav: 16 kHz mono. The recording is not kept. hint: a word to expect (the name listened for).
// quick: for hands-free listening - only as much of the model as the clip needs, and a small model when there is one
// hands-free talk: keeps the speech model loaded, so a sentence is read sooner (about 700 MB of memory)
void keep(bool on);

bool transcribe(const std::string& wav, std::string& text, std::string& err, const std::string& hint = "", bool quick = false);
}
