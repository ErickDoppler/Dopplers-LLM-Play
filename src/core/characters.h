// Characters the assistant can play. Their definitions are text files in DATA\personas, read each time they are needed,
// so they can be edited or added while the app runs. The safety and age rules are built into the app, not into the files.
#pragma once
#include <string>
#include <utility>
#include <vector>

namespace characters {
struct Character {
    std::string id, name, category;
    bool child = false;                                  // made for children: the children's rules apply
    bool free = false;                                   // "restrictions: none": no safety rules, no check of messages
    std::vector<std::pair<std::string, std::string>> fields;
    std::string get(const char* key) const;              // "" when not set
};
// every character of the files; problems: blocks that could not be used
std::vector<Character> all(std::string* problems = nullptr);
Character find(const std::string& id);                   // Default when there is no such character
Character current();                                     // the one chosen in Settings

// what is added to the instructions: the character, then the rules for the audience (none of those for a free one).
// known: the user sits at this PC or is logged in; childAge: "2-5", "6-9" or "10-14"
// adult: the 18+ switch of this PC. A children's character takes no notice of it
std::string prompt(const Character& c, bool known, const std::string& childAge, bool adult = false);

// what is answered, without asking the model, to sexual talk that involves anybody under 18
extern const char* const kNoMinors;
// asked before that answer is given, so that ordinary adult talk is not taken for it
extern const char* const kMinorQuestion;

// the name the user gave a character ("" when none), and the one listened for in hands-free talk
std::string called(const std::string& id);
std::string wakeName(const Character& c);
void setCalled(const std::string& id, const std::string& name);
// other words that call it, "a, b, c"
std::string aliases(const std::string& id);
void setAliases(const std::string& id, const std::string& list);
// how it sounds when read aloud: speed (1 = normal) and pitch (semitones). The user's choice, else the character file's
// "speed:" and "pitch:" lines. setSound with speed 0 goes back to the file's
struct Sound { double speed = 1, pitch = 0; bool own = false; };
Sound sound(const Character& c);
void setSound(const std::string& id, double speed, double pitch);

// The look at a message before it is answered: what the model is asked, and the note that goes with the message.
// adult with a character that has no restrictions: the message is only looked at for MINOR
// an answer to a child that holds such a word is written again
bool grownUpWords(const std::string& reply);
std::string gatePrompt(bool child, bool adult = false, bool free = false);
// verdict: the model's one word ("" when it gave none); the message's own words are looked at as well. "" = nothing to add
std::string gateNote(const std::string& verdict, const std::string& message, bool child);

// the second look at an answer meant for a child, and what to say when it may not be shown
std::string checkPrompt(const std::string& childAge);
std::string childFallback(const std::string& message);
}
