#include "Backtest.h"
#include "Cointegration.h"
#include "DataLoader.h"
#include "Evaluation.h"
#include "Filters.h"
#include "Kalman.h"
#include "Signals.h"
#include "Trading.h"
#include "Metrics.h"
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <ios>
#include <stdexcept>
#include <string>
#include <vector>
#include <iostream>
#include <iomanip>

//Shuts the gates on any day outside of the dates given
static void applyTradeWindow(std::vector<GateDay>& gates, const std::vector<std::string>& dates, const std::string& from, const std::string& until) {
	for (size_t index = 0; index < gates.size(); index++) { //every day
		if (!from.empty() && dates[index] < from) {
			gates[index].canEnter = false;
		}
		
		if (!until.empty() && dates[index] > until) 
		{
			gates[index].canEnter = false;
		}
	}
}

// Gets short name from a file path e.g "Data/Input/v_Data.csv"-> "v"
std::string shortName(const std::string& path)
{
	
	size_t slashPos = path.find_last_of('/');
	std::string name = "";
	
	if (slashPos == std::string::npos) {
		name = path;
	} else {
		name = path.substr(slashPos + 1);
	}
	size_t suffixPos = name.find("_Data");
	if (suffixPos != std::string::npos) {
		name = name.substr(0, suffixPos);
	}
	
	return name;
}

//loads both shares + cuts to the dates wanted
std::vector<AlignedBar> loadAlignedBars(const std::string& fileA, const std::string& fileB, const BacktestConfig& config) 
{
	std::vector<Bar> barsA = loadCSV(fileA);
	std::vector<Bar> barsB = loadCSV(fileB);
	std::vector<AlignedBar> bars = alignBars(barsA, barsB);

	if (!config.dataEnd.empty()) { //In date order-> take them off the end
		while (!bars.empty() && bars.back().date > config.dataEnd) {
			bars.pop_back();
			
		}

	}
	
	if (!config.dataStart.empty()) { //take early days off front
		size_t first = 0;
		while (first < bars.size() && bars[first].date < config.dataStart) { //finds the 1st day to keep
			first += 1;
		}
		bars.erase(bars.begin(), bars.begin() + (std::ptrdiff_t)first);
	}
	if (bars.size() < 2) {
		throw std::runtime_error("fewer than 2 common days: " + fileA + " / " + fileB);
	}
	return bars;
}

//runs every step of a backtest on a pair + returns the result
BacktestResult runBacktest(const std::string& fileA, const std::string& fileB, const BacktestConfig& config) {
	BacktestResult result;
	result.nameA = shortName(fileA);
	result.nameB = shortName(fileB);
	
	
	//1-> loads the prices of both shares
	std::vector<AlignedBar> bars = loadAlignedBars(fileA, fileB, config);
	result.bars = bars;
	
	
	
	//2 -> filter, z + gates only use days up to current 1
	result.kalman = runKalman(bars, config.kalman);
	result.z = rollingZScore(result.kalman.spread, config.zWindow, &result.zMean, &result.zSd);
	
	//half-life of the spread that a trade opened that day would hold
	result.halfLife = rollingFrozenHalfLife(bars, result.kalman, config.gates.ouWindow);
	
	//3-> these use a whole range so  must stop at tradeUntil
	size_t diagnosticEnd = result.kalman.spread.size();
	if (!config.tradeUntil.empty()) {
		while (diagnosticEnd > 0 && result.kalman.dates[diagnosticEnd - 1] > config.tradeUntil) { //Walk back to last allowed day
			diagnosticEnd -= 1;
		}
	} 
	
	//spread at index belongs to bar index+1-> so needs 1 more bar
	std::vector<AlignedBar> diagnosticBars(bars.begin(), bars.begin() + (std::ptrdiff_t)diagnosticEnd + 1);
	result.johansen = johansenTest(diagnosticBars);
	result.ou = fitOU(result.kalman.spread, 0, diagnosticEnd);
	

	//4-> works out the gates for each day
	GateParams gateParams = config.gates;
	gateParams.minHalfLife = config.minHalfLife;
	gateParams.maxHalfLife = config.maxHalfLife;
	result.gates = computeGates(bars, result.kalman, gateParams);
	if (!config.useGates) 
	{
		result.gates = openGates(result.gates);
	}
	applyTradeWindow(result.gates, result.kalman.dates, config.tradeFrom, config.tradeUntil);
	
	//5 -> does trades + works out stats
	result.trades = runTradingLoop(bars, result.kalman, result.z, result.zMean, result.zSd, result.halfLife, result.gates, config.trade, &result.dailyPnl);
	result.metrics = computeMetrics(result.trades, result.dailyPnl);
	result.verdict = judgePair(result.johansen, result.ou, result.trades, config.minHalfLife, config.maxHalfLife);
	return result;
}

//saves a run as 3 CSV files -> days, trades + settings

void exportRun(const BacktestResult& result, const BacktestConfig& config, const std::string& prefix) 
{
	//Makes a folder for files if there isn't one already
	std::filesystem::path folder = std::filesystem::path(prefix).parent_path();
	
	if (!folder.empty()) {
		std::filesystem::create_directories(folder);
	}
	
	//prints enough digits that none of accuracy's lost
	int fullDigits = 17;
	
	// 1 -> a row for every day
	std::ofstream dailyFile(prefix + "_daily.csv");

	if (!dailyFile) { 
		throw std::runtime_error("couldnt write " + prefix + "_daily.csv");
	}
	dailyFile << "index,date,closeA,closeB,betaPrior,canEnter,dailyPnl\n" << std::setprecision(fullDigits);
	for (size_t index = 0; index < result.kalman.spread.size(); index++) 
	{
		dailyFile << index << "," << result.kalman.dates[index] << ",";
		dailyFile << result.bars[index + 1].closeA << "," << result.bars[index + 1].closeB << ",";
		dailyFile << result.kalman.betaPrior[index] << "," << (int)result.gates[index].canEnter << ","; //1 if a trade could open
		dailyFile << result.dailyPnl[index] << "\n";
	}
	
	//2-> a row for every trade
	std::ofstream tradesFile(prefix + "_trades.csv");
	if (!tradesFile) {
		throw std::runtime_error("couldnt write " + prefix + "_trades.csv");
	}
	
	tradesFile << "entryDate,exitDate,direction,zEntry,zExit,pnl,cost,netPnl,entryNotional,holdingDays,exitReason\n";
	tradesFile << std::setprecision(fullDigits);
	for (const PairTrade& thisTrade : result.trades) { //a row for every trade
		tradesFile << thisTrade.entryDate << "," << thisTrade.exitDate << "," << thisTrade.direction << "," << thisTrade.zEntry << "," << thisTrade.zExit << ",";
		
		tradesFile << thisTrade.pnl << "," << thisTrade.cost << "," << thisTrade.netPnl << "," << thisTrade.entryNotional << ",";
		
		
		tradesFile << thisTrade.holdingDays << "," << thisTrade.exitReason << "\n";
	} 

	
	//3 ->costs used + results so Python can compare
	std::ofstream paramsFile(prefix + "_params.csv");
	if (!paramsFile) 
	{
		throw std::runtime_error("couldnt write " + prefix+"_params.csv");
	}
	paramsFile << "capital,costBps,commissionPerExecution,trades,netPnl,sharpe,maxDrawdown,avgExposure\n";
	paramsFile << std::setprecision(fullDigits);
	paramsFile << config.trade.capital << "," << config.trade.costBps << "," << config.trade.commissionPerExecution << ",";
	paramsFile << result.metrics.trades << "," << result.metrics.netPnl << "," << result.metrics.sharpe << "," << result.metrics.maxDrawdown << ",";
	paramsFile << result.metrics.avgExposure << "\n";
}

//prints a full report of this run
void outputBacktest(const BacktestResult& result, const std::string& run) {
	std::cout << "\n============ " << result.nameA << " / " << result.nameB;

	if (!run.empty()) { //e.g train/test
		std::cout << "   (" << run << ")";
	}
	
	std::cout << " ============\n";
	
	//only trades are limited to dates ->everything else uses all days
	if (!run.empty()) {
		std::cout << "(filter + z-scores use all dates, trades only happen inside the run's window)\n";
		
	}
	
	outputJohansenResults(result.johansen);
	outputKalmanResults(result.kalman);
	outputOUResults(result.ou);
	outputZScoreResults(result.z, result.kalman);
	outputGateStats(result.gates);
	outputPairVerdict(result.verdict, result.ou);
	outputMetrics(result.metrics);
	outputNISResults(result.kalman, 100, result.kalman.spread.size());
}

// prints heading row of a table
void outputSummaryHeader() {
	std::cout << std::left << std::setw(12) << "pair";
	std::cout << std::setw(16) << "run";
	std::cout << std::right << std::setw(8) << "trades";
	std::cout << std::setw(8) << "win%";
	std::cout << std::setw(7) << "stops";
	std::cout << std::setw(11) << "gross";
	std::cout << std::setw(11) << "cost";
	std::cout << std::setw(11) << "net";
	std::cout << "   tradable?\n" << std::string(94, '-') << "\n";

}

//prints a run as a single row of table
void outputSummaryRow(const BacktestResult& result, const std::string& run) {
	double gross = 0;
	double cost = 0;
	double net = 0;
	size_t wins = 0;
	size_t stops = 0;
	for (const PairTrade& thisTrade : result.trades) {
		gross += thisTrade.pnl;
		cost += thisTrade.cost;
		net += thisTrade.netPnl;
		if (thisTrade.netPnl > 0) {
			wins += 1;
		}

		if (thisTrade.exitReason == "stop") {
			stops += 1;
		}
	}
	double winRate = 0.0;
	if (!result.trades.empty()) {
		winRate = 100.0 * (double)wins / (double)result.trades.size();
	}

	std::cout << std::left << std::setw(12) << (result.nameA + "/" +result.nameB);
	std::cout << std::setw(16) << run; //so rows for same pair can be told apart
	std::cout << std::right << std::fixed;
	std::cout << std::setw(8) << result.trades.size();
	std::cout << std::setw(8) << std::setprecision(1) << winRate;
	std::cout << std::setw(7) << stops;
	std::cout << std::setw(11) << std::setprecision(0) << gross;
	std::cout << std::setw(11) << cost;
	std::cout << std::setw(11) << net;
	
	if (result.verdict.tradable) {
		std::cout << "    yes\n";
	}
	else {
		std::cout << "    no\n";
		
	}
	
	std::cout << std::defaultfloat << std::setprecision(6);
}
