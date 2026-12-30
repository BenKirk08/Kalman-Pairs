#include "Trading.h"
#include "DataLoader.h"
#include "Filters.h"

#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <vector>
#include <iostream>

//goes through every day + returns trades it made
std::vector<PairTrade> runTradingLoop(const std::vector<AlignedBar>& bars, const KalmanOutput& kalman, const std::vector<double>& z, const std::vector<double>& zMean, const std::vector<double>& zSd, const std::vector<double>& halfLife,
		const std::vector<GateDay>& gates, const TradeParams& params, std::vector<double>* dailyPnlOut) {
	std::vector<PairTrade> trades;
	if (dailyPnlOut) { //1 entry per day ->0 if nothing's held
		dailyPnlOut->assign(z.size(),0.0);
		
	}
	
	//0 = no trade, +1 = long spread, -1 = short spread
	int state = 0;
	//after a stop/timeout-> wait for z to calm down 1st
	bool coolOff = false;
	double sharesA = 0;
	double sharesB = 0;
	size_t entryIndex = 0;  //day trade was entered
	double alpha0 = 0;
	double beta0 = 0;
	double mean0 = 0;
	
	//all kept from entry day -> the filter moves on but our shares dont
	double sd0 = 0;
	double zHold = 0; //z exit rules look at
	
	//Days this trade's given to revert-> 0 means no limit
	size_t timeoutDays = 0;
	
	PairTrade openTrade{};
	
	for (size_t index = 0; index < z.size(); index++) {  //every day -> sell 1st then buy
		
		if (!std::isnan(z[index])) { //only once there's a z
			const AlignedBar& bar = bars[index + 1]; //index+1 as Kalman only starts on 2nd day 
			
			if (state == 0) {
				if (coolOff) { //waiting after a stop/timeout
					if (std::abs(z[index]) < params.entryZ) {
						coolOff = false;
					}
				}
				else if (gates[index].canEnter && std::abs(z[index]) > params.entryZ && std::abs(z[index]) < params.maxEntryZ) { //stretched enough but not so far that its  broken
					if (z[index] < 0) {  // Cheap -> buy spread, else sell it
						state = +1;
					}
					else {
						state = -1;
					}

					sharesA = params.capital / bar.closeA;
					
					

					// Beta times the dollars in A
					sharesB = kalman.betaPrior[index] * params.capital / bar.closeB;
					openTrade = {};
					openTrade.entryDate = bar.date;
					openTrade.direction = state;
					openTrade.zEntry = z[index];
					entryIndex = index;
					
					// save today's relationship so exits are judged against it
					alpha0 = kalman.alphaPrior[index];
					beta0 = kalman.betaPrior[index];
					mean0 = zMean[index];
					
					//can't be 0 as z was a real number
					sd0 = zSd[index];
					

					//In case data ends today 
					zHold = z[index];
					double halfLifeNow = halfLife[index]; //timeout's worked out from half-life known today
					
					if (params.timeoutHalfLives > 0.0 && !std::isnan(halfLifeNow) && halfLifeNow >= 0.0) {
						timeoutDays = (size_t)std::ceil(params.timeoutHalfLives * halfLifeNow); //round up
						
						if (timeoutDays < 1) { //always gets atleast 1 day
							timeoutDays = 1;
						}
					}
					else { //no half-life -> so only target/stop can close it
						timeoutDays = 0;
					}
				}
			}
			else {
				if (dailyPnlOut) { //today's profit since yesterday's close
					(*dailyPnlOut)[index] = state * (sharesA * (bar.closeA - bars[index].closeA) - sharesB * (bar.closeB - bars[index].closeB));
					
				}
				
				if (params.frozenExit) { //Picks the z that exits look at 
					//puts today's prices into relationship from entry day
					double frozenSpread = bar.lnCloseA - (alpha0 + beta0 * bar.lnCloseB);
					zHold = (frozenSpread - mean0) / sd0;
				}
				else {  //live z-> drifts back to 0 even if prices dont
					zHold = z[index];
					
				}
				
				// target = z back to normal, stop = z went further away
				bool target = (state == +1 && zHold >= -params.exitZ) || (state == -1 && zHold <= params.exitZ);
				bool stop = (state == +1 && zHold < -params.stopZ) || (state == -1 && zHold > params.stopZ);
				bool timeout = !target && !stop && timeoutDays > 0 && (index - entryIndex) >= timeoutDays;  //only counts if neither of the others happened
				
				if (target || stop || timeout)
				{
					const AlignedBar& entryBar = bars[entryIndex + 1]; //Day we got in
					
					//State flips it for a short
					openTrade.pnl = state * (sharesA * (bar.closeA - entryBar.closeA)
							- sharesB * (bar.closeB - entryBar.closeB));
					
					//cost is a fraction of everything bought + sold
					double entryNotional = sharesA * entryBar.closeA + sharesB * entryBar.closeB;
					double exitNotional = sharesA * bar.closeA + sharesB * bar.closeB;
					openTrade.cost = params.costBps * (entryNotional +exitNotional) + 4.0 * params.commissionPerExecution; //4 orders per trade
					openTrade.netPnl = openTrade.pnl - openTrade.cost;
					
					//needed for stats later
					openTrade.entryNotional = entryNotional;
					if (dailyPnlOut) { //costs come off on exit day
						(*dailyPnlOut)[index] -= openTrade.cost;
					}
					
					openTrade.exitDate = bar.date;
					openTrade.zExit = zHold; //z that caused exit
					openTrade.holdingDays = (int)(index -entryIndex); //entry day isn't counted
					
					if (stop) {
						openTrade.exitReason = "stop";
					}
					else if (target) {
						openTrade.exitReason = "target";
					}
					else {
						openTrade.exitReason = "timeout";
					}
					
					trades.push_back(openTrade);
					state = 0;
					if (stop || timeout) { //didn't work so wait b4 trying again
						coolOff = true;
						
					}
				}
				
			}

		}
	}
	
	//data ended while still in a trade-> close on last day
	if (state != 0) 
	{
		const AlignedBar& lastBar = bars.back();
		const AlignedBar& entryBar = bars[entryIndex + 1];
		openTrade.pnl = state * (sharesA * (lastBar.closeA - entryBar.closeA) - sharesB * (lastBar.closeB - entryBar.closeB));
		
		double entryNotional = sharesA * entryBar.closeA + sharesB * entryBar.closeB;
		double exitNotional = sharesA * lastBar.closeA + sharesB * lastBar.closeB;
		openTrade.cost = params.costBps * (entryNotional + exitNotional) + 4.0 * params.commissionPerExecution;
		openTrade.netPnl = openTrade.pnl - openTrade.cost;
		openTrade.entryNotional = entryNotional;
		if (dailyPnlOut) {  //costs come off on last day
			(*dailyPnlOut)[z.size() - 1] -= openTrade.cost;
		}
		
		openTrade.exitDate = lastBar.date;
		
		//last z exit rules saw
		openTrade.zExit = zHold;
		openTrade.holdingDays = (int)(z.size() - 1 - entryIndex);
		openTrade.exitReason = "end";
		trades.push_back(openTrade);
	}
	
	return trades;
}

