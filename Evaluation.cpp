#include "Evaluation.h"
	
#include <iomanip>
#include <iostream>

//checks a pair against all 3 of rules
PairVerdict judgePair(const JohansenResult& johansen, const OUResult& ou, const std::vector<PairTrade>& trades, double minHalfLife, double maxHalfLife) {
	PairVerdict verdict{};
	verdict.cointegrated = johansen.isCointegrated;
	verdict.halfLifeOK = ou.meanReverting &&  //must revert + be inside the band
			ou.halfLife >= minHalfLife && ou.halfLife <= maxHalfLife;
	
	
	//average profit of a trade compared to its average cost
	double avgNet = 0;
	double avgCost = 0;
	
	for (const PairTrade& thisTrade : trades) {
		avgNet += thisTrade.netPnl;
		avgCost += thisTrade.cost;
	}
	
	if (!trades.empty()) { 
		avgNet /= (double)trades.size();
		avgCost /= (double)trades.size();
	}

	//must make over 2 times its cost to be worth it
	verdict.economicsOK = !trades.empty() && avgNet > 2.0 * avgCost;
	
	verdict.tradable = verdict.cointegrated && verdict.halfLifeOK && verdict.economicsOK;
	return verdict;
}

//turns true / false into the word thats shown
static std::string passOrFail(bool passed) {
	if (passed) {
		return "PASS";
	}
	return "FAIL";
}

//prints final decision for a pair
void outputPairVerdict(const PairVerdict& verdict, const OUResult& ou) 
{
	std::cout << "\n<------Pair Verdict------>\n";
	std::cout << "cointegration: " << passOrFail(verdict.cointegrated) << "\n";
	std::cout << "half-life:     " << passOrFail(verdict.halfLifeOK);
	std::cout << std::fixed << std::setprecision(2) << " (" << ou.halfLife << " days, band 0.5-30)\n";
	std::cout << "economics:     " << passOrFail(verdict.economicsOK);
	std::cout << " (avg trade vs 2x avg cost)\n";
	
	if (verdict.tradable) {
		std::cout << "==> TRADABLE\n";
	}
	else {
		std::cout << "==> NOT TRADABLE\n";
	}
	
	std::cout << std::defaultfloat << std::setprecision(6); //put number format back to normal
	
} 



