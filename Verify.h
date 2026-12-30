#pragma once

#include <string>

//checks new engine gives same answers as old code -> 0 = all match
int runVerify(const std::string& listFile, bool all, unsigned threads, int firstTestYear, int lastTestYear);
