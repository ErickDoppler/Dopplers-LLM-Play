// The app's own voices and its speech detector: the model files in MODEL, run by this app.
#pragma once
#include <string>
#include <utility>
#include <vector>

namespace tts {

const int kRate = 24000;                        // samples a second of what speak() returns

bool ukReady();                                 // the files of a voice (or of the detector) are all there
bool enReady();
bool vadReady();

struct Request {
    std::string text, voice, style, lang;       // lang "en": the English voice, otherwise the Ukrainian one
    double speed = 1, pitch = 0;                // pitch in semitones
    std::vector<std::pair<std::string, std::string>> sounds;    // the user's own: word -> "V AE1 L"
};
// false with the reason when the voice cannot speak; no samples when there is nothing to say. Empty text only loads it.
bool speak(const Request& r, std::vector<float>& audio, std::string& err);

std::string englishVoices();                    // the list that came with the model, as JSON; empty without one

// the microphone's sound as it comes: how likely this piece holds speech (0 to 1), -1 when it was too short to tell
bool hear(const float* samples, size_t n, int rate, float& speech, std::string& err);
// a finished stretch, listened to again from a clean start: for how many seconds it holds a voice
bool judge(const float* samples, size_t n, int rate, float& seconds, std::string& err);

}  // namespace tts
