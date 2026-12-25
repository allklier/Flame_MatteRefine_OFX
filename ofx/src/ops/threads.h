// How many threads the operations may use: the machine's, unless a caller sets a limit
// (matterefine-run --threads; the plugins never do). The result does not depend on it.
#pragma once

namespace mr {

int hardwareThreads();          // the limit if one is set, else std::thread::hardware_concurrency()
void setThreadLimit(int n);     // process-wide; 0 = no limit. Not while an operation runs

}  // namespace mr
