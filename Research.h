#pragma once

#include <cstddef>
#include <string>
#include <vector>
#include "Engine.h"

//trades lots of pairs at once w/1 lot of money

/**
 * Settings
 */

//Different ways to get the hedge-> same pairs in each so can compare
enum Arm {
	
	
	ARM_KALMAN = 0,
	ARM_STATIC,
	ARM_KALMAN_STATIC_LEGS,
	ARM_ROLLING_OLS,
	ARM_STATIC_TRAIN_Z,
	ARM_COUNT
};

const char* armName(int arm);
const char* armLabel(int arm); //K, S, KS, SR, ST 

//every setting for a run w/lots of pairs
struct ResearchConfig {
	//Settings for which pairs get used
	std::string pairList; //Label,fileA,fileB,group
	std::string membersFile = "tools/sp500_members.csv";  //ticker,dateAdded,sector
	std::string dataFixesFile = "tools/data_fixes.csv"; //list of bad prices to fix (empty = none)
	bool pointInTime = true; //Only use a share once  its in index
	std::vector<std::string> exclude = {"v_ma", "xom_cvx", "ko_pep"}; //left out as rules were made using them
	bool swapLegs = false; //swaps A + B

	//only years used for testing
	int firstTestYear = 2008;
	int lastTestYear = 2026;
	int windowMonths = 12; //12 or 6
	int trainYears = 3;  //years to learn from b4 each test

	size_t minTrainBars = 740; //3 years is about 756

	double selectMinHalfLife = 0.5;
	double selectMaxHalfLife = 30.0; //half-life must be between these
	double selectMargin = 1.0; //how far past critical value it must be
	
	//settings that're the same for each pair
	BacktestConfig base;
	bool halfLifeGate = true;
	double minBeta = 0.25;
	double maxBeta = 4.0; //hedge ratio must be between these
	size_t rollingOlsWindow = 750;
	FillModel fill = FillModel::NextOpen; //Decided at close + bought next morning
	double rebase = 100.0; //both prices start at this (0 = off)
	int banFrom = 20080919;
	int banUntil = 20081008; //Short selling banks was banned in 2008
	int banSignalFrom = 20080918;
	int banSignalUntil = 20081007; //1 day earlier as orders go through next day
	
	//settings for the money + limits
	double capital = 1000000.0; //dollars-> never changes
	double costPerExecution = 0.0005; //0.05% each time 
	double borrowPerYear = 0.005; // 0.5% a year to borrow shares
	bool equalRisk = true; //false -> same size for every trade
	double riskPerTrade = 0.0001; //How much each trade should move in a day

	double grossPerTrade = 0.02; //only used if equalRisk is false

	
	bool caps = true; //false-> no limits below
	double maxTradeGross = 0.04;
	double maxTickerGross = 0.10;
	double maxBookGross = 2.0; //x capital
	
	//Closes a trade if there's been no price for this many days
	int strandAfterSessions = 10;
	
	bool arms[ARM_COUNT] = {true, true, true, true, true}; // which to run
	std::string outPrefix; //empty ->doesnt save
	unsigned threads = 0; //0 ->use them all
	
	//Drops prices after this date (0 = keep all)
	int dataEnd = 0;
	int designUntil = 0; //only changes how report's split up
	bool quiet = false;  //doesn't print results
	
};


/**
 * Results
 */

//totals of an arm for a day
struct DailyRow {
	int date = 0;
	double pnl = 0; //after costs
	double cost = 0;
	double borrow = 0; //already taken off pnl
	double gross = 0;   //total size of open trades
	int openCount = 0;
	double reserved = 0; //open trades + orders waiting
};


//a trade w/its real size + costs
struct PortfolioTrade {
	int id = 0;
	int pair = 0; //index in labels
	int window = 0;
	int signalDate = 0;
	int entryDate = 0;
	int exitDate = 0; //0 ->still open
	int direction = 0; //1 = long A short B, -1 = other way
	double zEntry = 0;
	double zExit = 0;
	double beta = 0;
	// Sigma = how much spread moves in a day
	double sigma = 0;
	double scale = 0; //x engine's normal size
	double gross = 0;
	double grossPnl = 0;
	double cost = 0;
	
	double borrow = 0;
	double netPnl = 0; //after everything
	int holdingDays = 0; //trading days
	ExitReason reason = ExitReason::None;
};

//stats of an arm between 2 dates
struct PortfolioMetrics {
	size_t days = 0; //Includes days w/no trades
	double pnl = 0;
	double annualReturn = 0;
	double annualVol = 0; //share of capital
	double sharpe = 0;
	double sharpeSE = 0; //how far out Sharpe could be
	double maxDrawdown = 0; // biggest drop from the top
};

//works out Sharpe etc between 2 dates
PortfolioMetrics portfolioMetrics(const std::vector<DailyRow>& daily, double capital, int from, int until);

// how many pairs got through each step of a test
struct WindowRow {
	
	int from = 0;
	
	int until = 0; //1st + last day
	size_t alive = 0; //had prices by then
	size_t members = 0; //+ both in index
	size_t eligible = 0; // + enough days to test
	size_t johansenPass = 0;

	
	size_t selected = 0;  // + passed
	size_t controls = 0;
	size_t controlsPass = 0; //Pairs only there to check test works
};

//1 day of 1 trade -> monte carlo needs these
struct TradeDay {
	int id = 0;
	int date = 0;
	
	double pnl = 0; //B4 costs
};

//Everything that came out of an arm
struct ArmResult {
	std::vector<DailyRow> daily;
	std::vector<TradeDay> tradeDays;
	std::vector<PortfolioTrade> trades; // closed ones 1st then any still open
	size_t orders = 0;
	size_t approved = 0;
	size_t approvedFills = 0;
	size_t refusedBookCap = 0;
	size_t refusedTickerCap = 0;
	size_t refusedNoRisk = 0; //Same order can be refused on lots of days
	size_t scaledByTradeCap = 0; //made smaller to fit limit
	size_t betaRefusals = 0;
	size_t stranded = 0; //closed as prices stopped
	size_t withdrawn = 0; //Cancelled as pair failed next test
	double reconcile = 0; //should be 0
	
};

//results of every arm + window
struct ResearchResult {
	std::vector<std::string> labels;
	std::vector<std::string> groups;
	std::vector<WindowRow> windows;
	ArmResult arm[ARM_COUNT];
	int firstDate = 0;
	int lastDate = 0;
	int firstTestDate = 0;
	size_t pairs = 0;
	
	size_t controls = 0;
	size_t excluded = 0;
	size_t pairBars = 0;
	size_t distinctEligible = 0;
	size_t distinctSelected = 0; // passed at least once
	size_t closeFallbackFills = 0;
	size_t screenErrors = 0; //couldn't be tested
	size_t droppedPairs = 0;
	std::vector<std::string> fixesApplied; //1 line for each fix
	std::vector<int> marketDates;  //S&P 500 to compare against
	std::vector<double> marketCloses;
	double seconds = 0;
	
};

//A date range thats in the report
struct ReportPeriod 
{
	std::string key;
	std::string label;
	int from = 0;
	int until = 0;
};



/**
 * Functions
 */

std::vector<ReportPeriod> reportPeriods(const ResearchConfig& config, const ResearchResult& result);

// does a whole run + returns every result
ResearchResult runResearch(const ResearchConfig& config);

// Prints a report of results
void printResearch(const ResearchConfig& config, const ResearchResult& result);

//saves all of results as CSV files
void writeResearch(const ResearchConfig& config, const ResearchResult& result);

//"BackTester walkforward"
int runWalkForwardCommand(int argc, char* argv[]);



