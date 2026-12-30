#include "WalkForward.h"
#include "DataLoader.h"
#include "Kalman.h"
#include "Metrics.h"

#include <cstddef>
#include <iomanip>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

//Finds 1st + last index between 2 dates-> empty means no limit
static void indexRange(const std::vector<std::string>& dates, const std::string& from, const std::string& until, size_t& start, size_t& end) {
	start = 0;
	
	while (start < dates.size() && !from.empty() && dates[start] < from) // skips days b4 the start
	{
		start += 1;
	}
	end = start;
	
	while (end < dates.size() && (until.empty() || dates[end] <= until)) {
		
		end += 1;
	}
}


//stats using only what was known by a date
static Metrics trainMetrics(const BacktestResult& result, const std::string& until) {
	std::vector<PairTrade> closedTrades;

	for (const PairTrade& thisTrade : result.trades) {
		if (thisTrade.exitDate <= until) {
			closedTrades.push_back(thisTrade);
		} 
	}
	
	std::vector<double> dailyPnl = result.dailyPnl;
	for (size_t index = 0; index < dailyPnl.size(); index++) { //adds up profit until the training ends
		if (result.kalman.dates[index] > until) {
			dailyPnl[index] = 0.0;
		}
	}
	
	return computeMetrics(closedTrades, dailyPnl);
}

//finds Q + R that fit training days best -> doesnt look at profit
static void estimateKalman(const std::vector<AlignedBar>& bars, KalmanParams& params, const ParamGrid& grid, const std::string& from, const std::string& until, size_t burnIn) {
	std::vector<double> rGrid = grid.R;
	if (params.adaptiveR) {
		rGrid = std::vector<double>{params.R};
	}

	
	double bestLikelihood = -std::numeric_limits<double>::infinity();
	KalmanParams best = params; // kept if nothings better
	for (double q : grid.Q) {
		for (double r : rGrid) {
			KalmanParams trial = params;
			trial.Q = q;
			trial.R = r;
			KalmanOutput kalman = runKalman(bars, trial);

			size_t start;
			size_t end;
			indexRange(kalman.dates, from, until, start,end);
			
			if (start < burnIn) { //filter's still settling b4 this
				start = burnIn;
			}
			
			double likelihood = kalmanLogLikelihood(kalman, start, end);
			
			if (likelihood > bestLikelihood) { //draw ->keeps earlier 1
				bestLikelihood = likelihood;
				best = trial;
			}
		}
		
		
	}
	
	params = best;
	
}


//Goes  year by year-> learn then trade
WalkForwardResult runWalkForward(const std::string& fileA, const std::string& fileB, const BacktestConfig& base, const WalkForwardParams& params, const ParamGrid& grid) 
{
	WalkForwardResult result;
	result.nameA = shortName(fileA);
	result.nameB = shortName(fileB);
	result.refit = params.refit;
	result.adaptiveR = base.kalman.adaptiveR;
	
	std::vector<AlignedBar> bars = loadAlignedBars(fileA, fileB, base); //same days runBacktest will use

	result.oosDailyPnl.assign(bars.size() - 1, 0.0); // 1 for each day
	
	for (int year = params.firstTestYear; year <= params.lastTestYear; year++) { //every test year
		FoldResult fold;
		fold.testYear = year;
		
		//picks years to learn from-> ones just b4 test year
		std::string trainFrom = "";
		if (params.trainYears > 0)
		{
			trainFrom = std::to_string(year - params.trainYears) + "-01-01";
		}
		
		std::string trainUntil = std::to_string(year - 1) + "-12-31";
		std::string testFrom = std::to_string(year) + "-01-01";
		std::string testUntil = std::to_string(year) + "-12-31";
		BacktestConfig config = base; //every year starts from same settings
		
		if (params.refit) {
			//1 -> picks the filter settings that fit best
			estimateKalman(bars, config.kalman, grid, trainFrom, trainUntil, params.likelihoodBurnIn);
			
			
			//2-> picks trading settings w/the best Sharpe
			double bestSharpe = -std::numeric_limits<double>::infinity();
			bool found = false;
			BacktestConfig best = config;
			Metrics bestMetrics{};
			
			for (double entryZ : grid.entryZ) { //tries every mix of settings
				for (double exitZ : grid.exitZ)
				{
					for (size_t zWindow : grid.zWindow) { 
						BacktestConfig trial = config;

						trial.trade.entryZ = entryZ;
						trial.trade.exitZ = exitZ;
						trial.zWindow = zWindow;
						
						//only trade in years it's learning  from
						trial.tradeFrom = trainFrom;
						trial.tradeUntil = trainUntil;
						
						Metrics metrics = trainMetrics(runBacktest(fileA, fileB, trial), trainUntil);
						if (metrics.trades >= params.minTrainTrades) { //enough trades to mean something 
							if (metrics.sharpe > bestSharpe) {
								bestSharpe = metrics.sharpe;
								best = trial;
								bestMetrics = metrics;
								found = true;
							}

						}
					}
				} 

			}
			
			//only trade if it actually made money in training
			fold.traded = found && bestSharpe > 0.0;
			
			if (found) {
				config = best;
				fold.trainSharpe = bestSharpe;
				fold.trainTrades = bestMetrics.trades;
			}
			
		} else { //same settings each year -> still scored so can compare
			
			BacktestConfig trial = config;
			
			trial.tradeFrom = trainFrom;
			trial.tradeUntil = trainUntil;
			Metrics metrics = trainMetrics(runBacktest(fileA, fileB, trial), trainUntil);
			fold.trainSharpe = metrics.sharpe;
			
			fold.trainTrades = metrics.trades;
			fold.traded = true; //always trades
		}
		
		fold.Q = config.kalman.Q;
		fold.R = config.kalman.R;
		fold.entryZ = config.trade.entryZ;
		fold.exitZ = config.trade.exitZ;
		fold.zWindow = config.zWindow;
		
		
		//3 -> trades the test year -> this is result that counts
		if (fold.traded) {
			config.tradeFrom = testFrom;  //only open in a test year
			
			
			
			//trades can still close after it
			config.tradeUntil = testUntil;
			BacktestResult testRun = runBacktest(fileA, fileB, config);
			
			fold.testTrades = testRun.trades;
			
			for (const PairTrade& thisTrade : testRun.trades)
			{
				fold.testNet += thisTrade.netPnl;
				result.oosTrades.push_back(thisTrade);
			}
			
			for (size_t index = 0; index < testRun.dailyPnl.size() && index < result.oosDailyPnl.size(); index++) //Add to 1 long timeline as years can overlap
			{
				result.oosDailyPnl[index] += testRun.dailyPnl[index];
			}
		}
		result.folds.push_back(fold);
	}
	
	result.oosMetrics = computeMetrics(result.oosTrades, result.oosDailyPnl);
	
	return result;
}

//prints 1 row per year then total
void outputWalkForward(const WalkForwardResult& result)
{
	std::cout << "\n============ walk forward: " << result.nameA << " / " << result.nameB << "   (";
	if (result.refit) {
		std::cout << "settings re-fit each year on the years before";
	}
	else {
		std::cout << "control: same settings every year";
	}
	
	if (result.adaptiveR)
	{
		std::cout << ", adaptive R) ============\n";
	}
	else {
		std::cout << ", fixed R) ============\n";
	}
	
	std::cout << std::left << std::setw(6) << "year";
	std::cout << std::right << std::setw(9) << "Q";
	std::cout << std::setw(9) << "R";
	std::cout << std::setw(7) << "entry";
	std::cout << std::setw(6) << "exit";
	std::cout << std::setw(8) << "window";
	std::cout << std::setw(13) << "trainSharpe";
	std::cout << std::setw(13) << "trainTrades";
	std::cout << std::setw(12) << "testTrades";
	std::cout << std::setw(10) << "testNet" << "\n";
	std::cout << std::string(93, '-') << "\n";

	for (const FoldResult& thisFold : result.folds) { //a row for every year
		std::cout << std::left << std::setw(6) << thisFold.testYear << std::right;
		std::cout << std::scientific << std::setprecision(0); //Q + R are tiny so show as 1e-06
		std::cout << std::setw(9) << thisFold.Q;
		if (result.adaptiveR) { //starting R doesnt matter if it adapts
			std::cout << std::setw(9) << "adapt";
		}
		else {
			std::cout << std::setw(9) << thisFold.R;
		}
		
		std::cout << std::fixed << std::setprecision(1);
		std::cout << std::setw(7) << thisFold.entryZ;
		std::cout << std::setw(6) << thisFold.exitZ;
		std::cout << std::setw(8) << thisFold.zWindow;
		std::cout << std::setprecision(2) << std::setw(13) << thisFold.trainSharpe;
		std::cout << std::setw(13) << thisFold.trainTrades;
		
		if (thisFold.traded) {
			std::cout << std::setw(12) << thisFold.testTrades.size();
			std::cout << std::setprecision(0) << std::setw(10) << thisFold.testNet << "\n";
		} else {
			
			std::cout << "   stood aside\n";
		}
	}

	//Puts the number format back to normal
	std::cout << std::defaultfloat << std::setprecision(6);
	if (result.oosTrades.empty()) { //Never traded
		std::cout << "\nno out of sample trades -> stood aside every year\n";
		return;
	}
	std::cout << "\nout of sample " << (result.folds.front()).testYear << "-" << result.folds.back().testYear;
	std::cout << ", all years combined:";
	outputMetrics(result.oosMetrics);
}

