#pragma once

#include "Kalman.h"

#include <cstddef>
#include <vector>

//How fast a spread pulls back to its mean (Ornstein-Uhlenbeck)
struct OUResult {
	double slope; //strength of the pull
	double halfLife; // trading days for a gap to halve
	bool meanReverting; //false if theres no pull back at all
};

OUResult fitOU(const std::vector<double>& spread, size_t start, size_t end); //end isn't included
void outputOUResults(const OUResult& ou);

//how far each spread is from its recent mean -> doesn't include today
std::vector<double> rollingZScore(const std::vector<double>& spread, size_t window, std::vector<double>* meanOut = nullptr, std::vector<double>* sdOut = nullptr); //optional -> mean + sd used for each z
void outputZScoreResults(const std::vector<double>& z, const KalmanOutput& kalman);

//half-life of the spread a trade actually holds-> used for timeouts 
std::vector<double> rollingFrozenHalfLife(const std::vector<AlignedBar>& bars, const KalmanOutput& kalman, size_t window); //window ends yesterday so can't see ahead


