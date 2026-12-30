#pragma once

#include "Cointegration.h"
#include "Trading.h"
#include "Signals.h"

//final decision on if a pair's worth trading / not
struct PairVerdict {

	bool cointegrated;
	bool halfLifeOK;
	bool economicsOK;  //makes enough to cover its costs
	bool tradable; //true if all 3 pass
};

//Checks a pair against the 3 rules + gives a verdict
PairVerdict judgePair(const JohansenResult& johansen, const OUResult& ou, const std::vector<PairTrade>& trades, double minHalfLife, double maxHalfLife);

void outputPairVerdict(const PairVerdict& verdict, const OUResult& ou);



