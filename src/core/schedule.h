// Saved scenarios run on a timer while the app is open (in the tray too). No language model takes part: the steps are
// replayed, the text of the last page is compared with the run before, and the result goes into a chat of the schedule.
// Nothing is asked during a run: a step that needs a permission stops it. Off unless "browser_schedules" is "on".
#pragma once
#include <string>
#include "util/json.h"

namespace schedule {
void start();                                      // the app's window exists
void stop();
bool enabled();
Json list(const std::string& owner);               // [{id,name,when,last,result,running}]
// when: "daily 08:00", "every 30m" or "every 2h" (5 minutes at least). The caller has the user's approval.
bool add(const std::string& owner, const std::string& name, const std::string& when, std::string& err);
bool remove(const std::string& owner, const std::string& id);
bool runNow(const std::string& owner, const std::string& id, std::string& err);
bool validWhen(const std::string& when);
// one test report, made as soon as the pages are free; it goes into that chat. The caller has the user's approval.
bool test(const std::string& owner, const std::string& name, const std::string& chat, std::string& err);
// for the tray: a counter and the text of the newest notice (a run that found a change or failed)
void latest(unsigned long& count, std::string& text);
}
