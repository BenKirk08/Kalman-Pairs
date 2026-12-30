#include "Metrics.h"
#include "Trading.h"

#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <iomanip>

static const double TRADING_DAYS = 252.0;  //Trading days in 1 year

//Works out  every stat for a list of trades
Metrics computeMetrics(const std::vector<PairTrade>& trades, const std::vector<double> &dailyPnl) {
	Metrics metrics {};
	metrics.trades = trades.size();
	double sumWins = 0;
	double sumLosses = 0;
	double sumHold = 0;
	double sumExposure = 0;
	for (const PairTrade& thisTrade : trades) { //Adds up every trade
		metrics.grossPnl += thisTrade.pnl;
		metrics.costs += thisTrade.cost;
		metrics.netPnl += thisTrade.netPnl;
		sumHold += thisTrade.holdingDays;
		sumExposure += thisTrade.entryNotional;

		//entry day isnt counted
		metrics.daysInMarket += (size_t)thisTrade.holdingDays;

		if (thisTrade.netPnl > 0) { // exactly 0 counts as a loss
			metrics.wins += 1;
			sumWins += thisTrade.netPnl;
		}
		else {
			metrics.losses += 1;
			sumLosses += thisTrade.netPnl;
		}
		
		if (thisTrade.exitReason == "stop") {
			metrics.stops += 1;
		}
		if (thisTrade.exitReason == "timeout") { 
			metrics.timeouts += 1;
		}
	}

	if (metrics.trades > 0) 
	{
		metrics.winRate = 100.0 * (double)metrics.wins / (double)metrics.trades;
		metrics.avgHoldingDays = sumHold / (double)metrics.trades;
		metrics.avgExposure = sumExposure / (double)metrics.trades;
		
		if (metrics.wins) { //check-> can't divide by 0
			metrics.avgWin = sumWins / (double)metrics.wins;
		}
		else { //Never won
			metrics.avgWin = 0.0;
		}
		
		if (metrics.losses) {
			metrics.avgLoss = sumLosses / (double)metrics.losses;
		}
		else 
		{
			metrics.avgLoss = 0.0;
		}
		
		if (sumLosses != 0.0) //above 1 means that it made money overall
		{
			metrics.profitFactor = sumWins / std::abs(sumLosses);
		}
		else {
			metrics.profitFactor = 0.0;
		}
	}
	
	//only measure from 1st to last day w/any profit or loss
	size_t firstDay = dailyPnl.size();
	
	//last day w/profit or loss
	size_t lastDay = 0;
	bool started = false;
	
	for (size_t index = 0; index < dailyPnl.size(); index++) { //finds the 1st + last day w/a trade
		if (dailyPnl[index] != 0.0) {
			if (!started) {  //entry days are 0 ->starts just after 1st entry
				firstDay = index;
				started = true;
			}
			lastDay = index;
		}
	}
	
	if (started && metrics.avgExposure > 0.0) { 
		metrics.liveDays = lastDay - firstDay + 1; //+1 as both ends count
		double capitalBase = metrics.avgExposure; //returns are measured against this
		
		double sum = 0;
		double sumSq = 0;
		double equity = 0;
		double peak = 0; //highest profit so far
		
		for (size_t index = firstDay; index <= lastDay; index++)
		{
			double dailyReturn = dailyPnl[index] / capitalBase;  //today's return as a fraction of capital
			sum += dailyReturn;
			sumSq += dailyReturn * dailyReturn;
			
			//Running total of profit
			equity += dailyPnl[index];
			if (equity > peak) {
				peak = equity;
			}
			
			double drawdown = peak - equity; //how far below peak
			if (drawdown > metrics.maxDrawdown) 
			{
				metrics.maxDrawdown = drawdown;
			}
		}
		
		double totalDays = (double)metrics.liveDays;
		double mean = sum / totalDays;
		
		//variance of a sample -> n-1
		double variance = 0.0;

		if (totalDays > 1.0) {
			variance = (sumSq - totalDays * mean * mean) / (totalDays - 1.0);
		}
		
		if (!(variance > 0.0)) { //rounding can leave it just below 0
			variance = 0.0;
		}
		
		double deviation = std::sqrt(variance);
		
		metrics.annualReturn = 100.0 * mean * TRADING_DAYS; //returns grow w/time
		metrics.annualVol = 100.0 * deviation * std::sqrt(TRADING_DAYS); //risk grows w/square root of time
		
		if (deviation > 0.0) 
		{
			metrics.sharpe = (mean / deviation) * std::sqrt(TRADING_DAYS);
		}
		else {
			metrics.sharpe = 0.0;
		}
		
		metrics.maxDrawdownPct = 100.0 * metrics.maxDrawdown / capitalBase;
		if (metrics.maxDrawdownPct > 0.0) {
			metrics.calmar = metrics.annualReturn / metrics.maxDrawdownPct;
		} else {
			
			metrics.calmar = 0.0;
		}
		
		metrics.timeInMarket = 100.0 * (double)metrics.daysInMarket / totalDays; //%
		
		
		//Total of every day has to match total of every trade
		double sumDaily = 0;
		
		for (double thisPnl : dailyPnl)
		{
			sumDaily += thisPnl;
		}
		metrics.pnlCheck = sumDaily - metrics.netPnl;
	}
	return metrics;
	
}

//prints all of the stats for a run
void outputMetrics(const Metrics& metrics) {
	std::cout << "\n<------Metrics------>\n" << std::fixed;
	std::cout << std::setprecision(2);
	std::cout << "trades " << metrics.trades << "   win rate " << metrics.winRate << "%";
	std::cout << "   stops " << metrics.stops;
	std::cout << "   timeouts " << metrics.timeouts;
	std::cout << "   avg hold " << metrics.avgHoldingDays << " days\n";
	
	std::cout << "avg win $" << metrics.avgWin << "   avg loss $" << metrics.avgLoss;
	std::cout << "   profit factor " << metrics.profitFactor << "\n";
	std::cout << "gross $" << metrics.grossPnl << "   costs $" << metrics.costs;
	std::cout << "   net $" << metrics.netPnl << "\n";
	std::cout << "capital base (avg gross exposure) $" << metrics.avgExposure;
	std::cout << "   time in market " << metrics.timeInMarket << "%\n";
	std::cout << "annual return " << metrics.annualReturn << "%";
	std::cout << "   annual vol " << metrics.annualVol << "%\n";
	std::cout << "SHARPE " << std::setprecision(3) << metrics.sharpe;
	std::cout << "   max drawdown $" << std::setprecision(2) << metrics.maxDrawdown;
	std::cout << " (" << metrics.maxDrawdownPct << "% of capital)";
	
	std::cout << "   calmar " << std::setprecision(2) << metrics.calmar << "\n";
	
	//if not about 0 then trades + daily profit dont agree
	if (std::abs(metrics.pnlCheck) > 0.01) 
	{
		std::cout << "!! P&L RECONCILIATION FAILED: " << metrics.pnlCheck << "\n";
	}

	//puts number format back to normal
	std::cout << std::defaultfloat << std::setprecision(6);
}


