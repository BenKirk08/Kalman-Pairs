//stats for 1 run-> from its trades + daily profit
#pragma once

#include <cstddef>
#include <vector>
#include "Trading.h"

//every stat for a run
struct Metrics {
	//how many of each type of trade there were
	size_t trades = 0;
	size_t wins = 0;
	size_t losses = 0;
	size_t stops = 0;
	size_t timeouts = 0; //took too long to come back
	double winRate = 0; //% of trades that made money after costs
	double avgWin;
	double avgLoss;  //average  loss-> never positive 
	double profitFactor = 0; //total wins / total losses
	double avgHoldingDays = 0; //average days a trade's held
	
	//All in dollars + added up over every trade
	double grossPnl = 0;
	double costs = 0;
	double netPnl = 0;
	double avgExposure = 0;  // average dollars used per trade
	
	
	//these are worked out from profit of each day
	size_t liveDays = 0;
	size_t daysInMarket = 0; //total days spent holding a trade
	double timeInMarket = 0; // %
	double annualReturn = 0; // %
	double annualVol = 0; //% 
	double sharpe = 0; //yearly return / its risk
	double maxDrawdown = 0;  //Biggest fall from a peak in dollars
	double maxDrawdownPct = 0;  //same but as % of avgExposure
	double calmar = 0; //annualReturn / maxDrawdownPct
	double pnlCheck = 0; //daily total - trade total -> should be about 0
	
};

Metrics computeMetrics(const std::vector<PairTrade>& trades, const std::vector<double>& dailyPnl);
void outputMetrics(const Metrics& metrics);


