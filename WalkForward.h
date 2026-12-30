#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "Backtest.h"

//walk forward-> picks settings from past years then trades the next 1
//Small on purpose -> more settings means more chance 1 only looks good by luck
//All of the settings to try in training
struct ParamGrid {
	
	std::vector<double> Q = {1e-7, 3e-7, 1e-6, 3e-6, 1e-5};
	std::vector<double> R = {1e-6, 3e-6, 1e-5, 3e-5, 1e-4, 3e-4}; //not used if R's adaptive
	std::vector<double> entryZ = {2.0, 1.5, 2.5}; //Usual values 1st-> they win a draw
	std::vector<double> exitZ = {0.0, 0.5};
	std::vector<size_t> zWindow = {60, 40, 90};
};

//which years to learn from + test on
struct WalkForwardParams {
	int firstTestYear = 2020; //1st year traded
	int lastTestYear = 2026;
	int trainYears = 3; //Years to learn from (0 means use everything b4 it)
	bool refit = true; // false ->same settings every year so can  compare
	size_t minTrainTrades = 8; //Less than this + results are just luck
	size_t likelihoodBurnIn = 100; //skip early days as filter's still settling
};

//what was picked + what happened for 1 year 
struct FoldResult {
	
	int testYear = 0;
	double Q = 0;
	double R = 0; //Starting R if adaptive 
	double entryZ = 0;
	double exitZ = 0;
	size_t zWindow = 0;
	double trainSharpe = 0; //Sharpe on years it learned from
	size_t trainTrades = 0;
	bool traded = false;   //false ->nothing worked so didnt trade
	std::vector<PairTrade> testTrades; //only trades from test year
	double testNet = 0;
};

//results of every year added together
struct WalkForwardResult {

	
	std::string nameA;
	std::string nameB;
	bool refit = true;
	bool adaptiveR = false;
	std::vector<FoldResult> folds;
	std::vector<PairTrade> oosTrades; //Every test year joined together
	std::vector<double> oosDailyPnl; //daily profit of every test year
	Metrics oosMetrics;
};

//does every test year of a pair + adds them together
WalkForwardResult runWalkForward(const std::string& fileA, const std::string& fileB, const BacktestConfig& base, const WalkForwardParams& params, const ParamGrid& grid = ParamGrid());
void outputWalkForward(const WalkForwardResult& result);


