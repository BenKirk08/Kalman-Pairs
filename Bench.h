#pragma once

#include <string>

// times how fast engine is on a list of pairs
int runBench(const std::string& listFile, unsigned threads, int runs, bool withLegacy);

//runs every pair in a list + writes 1 row of results each 
int runBatchEngine(const std::string& listFile, const std::string& resultsFile, unsigned threads);
