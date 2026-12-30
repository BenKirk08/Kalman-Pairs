#pragma once

#include <cstddef>
#include <string>
#include <vector>
#include "Cointegration.h"
#include "Kalman.h"
#include "Signals.h"
#include "Trading.h"
#include "Filters.h"
#include "Evaluation.h"
#include "Metrics.h"

// all of the settings for a full run on a pair
struct BacktestConfig 
{
	KalmanParams kalman;

	size_t zWindow = 60;


	//only trades a pair w/a half-life between these (in trading days)
	double minHalfLife = 0.5;
	double maxHalfLife = 30.0;
	
	bool useGates = true;
	GateParams gates;
	TradeParams trade;
	
	// a trade can only open between these dates
	std::string tradeFrom = ""; //empty-> from start
	std::string tradeUntil = ""; // empty-> to end
	
	//Deletes prices after this date (tradeUntil only stops new trades)
	std::string dataEnd = "";
	
	//Deletes every price earlier than this date
	std::string dataStart = "";
	
};

// everything that came out of a run + what's needed to print it
struct BacktestResult 
{ 
	std::string nameA;
	std::string nameB;
	std::vector<AlignedBar> bars; //kept -> exportRun can write them out
	JohansenResult johansen;
	KalmanOutput kalman;
	OUResult ou;
	Metrics metrics;
	std::vector<double> dailyPnl;
	std::vector<double> z;
	std::vector<double> zMean;
	std::vector<double> zSd; //mean + sd used for each z
	std::vector<double> halfLife; //half-life known each day -> sets timeouts
	std::vector<GateDay> gates;
	std::vector<PairTrade> trades;
	PairVerdict verdict;
	
	
};

BacktestResult runBacktest(const std::string& fileA, const std::string& fileB, const BacktestConfig& config);


std::string shortName(const std::string& path);  //"Data/Input/v_Data.csv"-> "v"

//loads both files + lines them up by date
std::vector<AlignedBar> loadAlignedBars(const std::string& fileA, const std::string& fileB, const BacktestConfig& config);

//writes run to 3 CSVs so Python can check it
void exportRun(const BacktestResult& result, const BacktestConfig& config, const std::string& prefix);


void outputBacktest(const BacktestResult& result, const std::string& run = ""); //full report
void outputSummaryHeader(); //prints table heading
void outputSummaryRow(const BacktestResult& result, const std::string& run = "");  //Prints 1 row of table
