// trading loop-> goes through every day opening + closing pair trades
#pragma once

#include <string>
#include <vector>

#include "DataLoader.h"
#include "Kalman.h"
#include "Filters.h"

//rules that every trade has to follow
struct TradeParams {
	//dollars put into A per trade (B gets beta times this)
	double capital = 10000.0;
	double entryZ = 2.0;
	double exitZ = 0.0;
	
	//2 ways to fail -> stop if it moves further away, timeout if it stalls
	double stopZ = 3.5; //tried 6 but it made xom/cvx a lot worse
	double maxEntryZ = 3.5; //too stretched already so probably broken-> don't enter 
	double timeoutHalfLives = 5.0; //gives up after this many half-lives (0 means never)

	//fraction not bps (0.0005 = 5bps)-> paid at entry + exit
	double costBps = 0.0005;
	double commissionPerExecution = 0.0; //dollars per order-> 4 orders per trade 
	
	//true-> exits use spread from entry, false -> use live z
	bool frozenExit = true;
};

//A trade thats finished + how it went 
struct PairTrade
{
	std::string entryDate;
	std::string exitDate;
	
	//+1 = long A + short B, -1 = other way round
	int direction;
	double zEntry;
	double zExit; //z the exit rules looked at
	double pnl; //Dollars b4 costs
	double entryNotional; //dollars used at entry (A + B) 
	int holdingDays; //trading days only
	std::string exitReason; //target, stop, timeout or end (data ran out)
	double cost; // total cost of getting in + out
	double netPnl; //pnl - cost
};


//goes through every day + returns trades
std::vector<PairTrade> runTradingLoop(const std::vector<AlignedBar>& bars, const KalmanOutput& kalman, const std::vector<double>& z, //z at index belongs to bar index+1
		const std::vector<double>& zMean, const std::vector<double>& zSd, //mean + sd behind each z
		const std::vector<double>& halfLife, //sets the timeout of each trade
		const std::vector<GateDay>& gates, const TradeParams& params,
		std::vector<double>* dailyPnlOut = nullptr); //optional -> profit for each day
