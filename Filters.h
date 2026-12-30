#pragma once

#include <cstddef>
#include <vector>

#include "DataLoader.h"
#include "Kalman.h"

//gates-> decide which days a new trade can open
struct GateDay {
	
	bool hasEnoughHistory = false; //enough days for gates to work
	bool johansenOK = false; //pair's still cointegrated
	bool halfLifeOK = false; //spread still reverts at a tradable speed
	bool canEnter = false; //True if all of them pass
};

//settings for both of the gates
struct GateParams {
	size_t johansenWindow = 750; //about 3 trading years
	size_t ouWindow = 250; //about 1 trading year
	double minHalfLife; //both set from config 
	double maxHalfLife; //trading days (band includes both ends)
	
	//no. of fails in a row b4 gate shuts
	int closeAfter = 4;
	int openAfter = 3; //No. of passes in a row b4 it reopens
	size_t recomputeEvery = 5; //heavy test only ran once a week (5 trading days)
};

std::vector<GateDay> computeGates(const std::vector<AlignedBar>& bars, const KalmanOutput& kalman, const GateParams& params);

//gates always open-> shows what gates actually change
std::vector<GateDay> openGates(const std::vector<GateDay>& gates);

void outputGateStats(const std::vector<GateDay>& gates);


