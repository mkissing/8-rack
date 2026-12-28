// Counts forbidden calls (allocation, locks, file access) made by a thread while it is marked as audio thread.
#pragma once
extern "C" void rtEnter();
extern "C" int rtLeave();   // number of forbidden calls since rtEnter()
