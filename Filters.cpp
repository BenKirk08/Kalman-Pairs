#include "Filters.h"
#include "Cointegration.h"
#include "DataLoader.h"
#include "Signals.h"
#include <algorithm>
#include <cstddef>
#include <iomanip>
#include <iostream>
#include <vector>


//works out if gates are open for every day
std::vector<GateDay> computeGates(const std::vector<AlignedBar>& bars, const KalmanOutput& kalman, const GateParams& params) { 
	size_t totalDays = kalman.spread.size(); // total trading days
	std::vector<GateDay> gates(totalDays);
	
	bool gateOpen = false; //Shut until enough passes build up
	int failStreak = 0;
	int passStreak = 0;
	size_t warmUp = std::max(params.johansenWindow, params.ouWindow); //Must fill both windows 1st

	for (size_t index = warmUp; index < totalDays; index++) { //every day after there's enough history
		gates[index].hasEnoughHistory = true;
		
		//1-> rolling Johansen test-> does this pair still move together
		if ((index - warmUp) % params.recomputeEvery == 0) { //Slow test so only every few days
			size_t barEnd = index + 2; //spread at index belongs to bar index+1 ->so ends on today's bar
			size_t barStart = barEnd - params.johansenWindow; //start of window
			std::vector<AlignedBar> window(bars.begin() + (std::ptrdiff_t)barStart, bars.begin() + (std::ptrdiff_t)barEnd);
			
			bool pass = johansenTest(window).isCointegrated;
			if (pass) {
				passStreak += 1;
				failStreak = 0;
			}
			else {
				failStreak += 1;
				passStreak = 0;
			}

			if (gateOpen && failStreak >= params.closeAfter) //needs a few in a row-> so 1 odd test can't flip gate
			{
				gateOpen = false;
			}
			
			if (!gateOpen && passStreak >= params.openAfter) 
			{
				gateOpen = true;
			}
		}
		
		gates[index].johansenOK = gateOpen;

		//2 -> half-life has to be inside of band
		OUResult reversion = fitOU(kalman.spread, index - params.ouWindow, index); //uses days up to yesterday (not today)
		gates[index].halfLifeOK = reversion.meanReverting && reversion.halfLife >= params.minHalfLife && reversion.halfLife <= params.maxHalfLife;
		
		gates[index].canEnter = gates[index].johansenOK && gates[index].halfLifeOK;
	}
	return gates;
}

//Makes a copy of the gates w/every day open
std::vector<GateDay> openGates(const std::vector<GateDay>& gates) {
	std::vector<GateDay> opened = gates;
	for (GateDay& thisGate : opened) { //Same days but nothing's filtered out
		thisGate.canEnter = thisGate.hasEnoughHistory;
	}
	
	return opened;
}

//Prints how often each of gates was open
void outputGateStats(const std::vector<GateDay>& gates) {
	size_t liveDays = 0;
	size_t openDays = 0;
	size_t johansenFails = 0;
	size_t halfLifeFails = 0;

	for (const GateDay& thisGate : gates) { //adds up days
		if (thisGate.hasEnoughHistory) {
			liveDays += 1;
			if (thisGate.canEnter) {
				openDays += 1;
			}
			if (!thisGate.johansenOK) { //1 day can fail both so these can overlap
				johansenFails += 1;
			}
			if (!thisGate.halfLifeOK) {
				halfLifeFails += 1;
			}
			
		}

	}
	std::cout << "\n<------Regime Gates (days allowed to open a trade)------>\n" << std::fixed << std::setprecision(1);
	std::cout << "evaluated days: " << liveDays << "   gate open: " << openDays;
	std::cout << " (" << (100.0 * (double)openDays / (double)liveDays) << "%)\n";
	std::cout << "blocked by johansen: " << johansenFails;
	std::cout << "   half-life: " << halfLifeFails << "\n";
	std::cout << std::defaultfloat << std::setprecision(6); //put number format back to normal
}


