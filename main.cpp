//Start of program-> picks what to run from arguments
#include "Backtest.h"
#include "WalkForward.h"
#include "Holdout.h"
#include "Market.h"
#include "Verify.h"
#include "Bench.h"
#include "Research.h"
#include "Engine.h"

#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <iostream>
#include <iomanip>
#include <stdexcept>
#include <cmath>
#include <algorithm>

/**
 * Report
 */

//files for each pair -> older ones have dividends missing after 2023
struct ReportFiles {
	
	
	std::string cuk = "Data/Input/cuk_Data.csv";
	std::string ccl = "Data/Input/ccl_Data.csv"; //only in older files
	std::string xom;
	std::string cvx;
	std::string cola;
	std::string pepsi;
	std::string visa;
	std::string mastercard;
	std::string dataStart; //1st day used in the newer files
};

// picks the older / newer files for each pair
static ReportFiles reportFiles(bool oldData) {
	ReportFiles files;
	
	if (oldData) 
	{
		files.xom = "Data/Input/xom_Data.csv";
		
		files.cvx = "Data/Input/cvx_Data.csv";
		files.cola = "Data/Input/cola_Data.csv";
		files.pepsi = "Data/Input/pepsi_Data.csv";
		files.visa = "Data/Input/v_Data.csv";
		files.mastercard = "Data/Input/ma_Data.csv";
	}
	else {
		files.xom = "Data/Input/stooq/xom_Data.csv";
		files.cvx = "Data/Input/stooq/cvx_Data.csv";
		files.cola = "Data/Input/stooq/ko_Data.csv"; //Named differently in these
		files.pepsi = "Data/Input/stooq/pep_Data.csv";
		files.visa = "Data/Input/stooq/v_Data.csv";
		files.mastercard = "Data/Input/stooq/ma_Data.csv";
		
		
		//same 1st day as older files
		files.dataStart = "2016-07-05";
	}
	return files;
	
	
}

//does the normal report -> this runs if there's no arguments 
static int runAll(bool oldData) {
	ReportFiles files = reportFiles(oldData);
	std::string xomFile = files.xom;
	std::string cvxFile = files.cvx;
	std::string visaFile = files.visa;
	std::string mastercardFile = files.mastercard;
	
	//tells user that the last few years are hidden
	if (!oldData && !holdoutUnsealed()) {
		std::cout << "NOTE: the hold-out is sealed, so this report only sees prices up to ";
		std::cout << HOLDOUT_LAST_DEV_DATE_TEXT;
		std::cout << ". the README tables (2016-2026) need: ./build/BackTester --unseal-holdout\n\n";
	}
	std::cout << "=== single runs: train = 2016-2021, test = 2022-2026 (out of sample) ===\n";
	outputSummaryHeader();
	BacktestConfig config;
	config.dataStart = files.dataStart;
	
	BacktestConfig train = config;
	
	//no new trades after this
	train.tradeUntil = "2021-12-31";
	BacktestConfig test = config;
	
	//no trades b4 this but filter still sees all days
	test.tradeFrom = "2022-01-01";
	
	
	// does 3 date ranges for each of pairs
	outputSummaryRow(runBacktest(xomFile, cvxFile, train), "train 2016-21");
	outputSummaryRow(runBacktest(xomFile, cvxFile, test), "test 2022-26");
	outputSummaryRow(runBacktest(xomFile, cvxFile, config), "full 2016-26");
	outputSummaryRow(runBacktest(visaFile, mastercardFile, train), "train 2016-21");
	outputSummaryRow(runBacktest(visaFile, mastercardFile, test), "test 2022-26");
	outputSummaryRow(runBacktest(visaFile, mastercardFile, config), "full 2016-26");
	
	BacktestConfig adaptive = config; //Same but R changes over time
	adaptive.kalman.adaptiveR = true;
	outputSummaryRow(runBacktest(xomFile, cvxFile,adaptive), "full, adaptive R");
	outputSummaryRow(runBacktest(visaFile, mastercardFile, adaptive), "full, adaptive R");
	
	outputBacktest(runBacktest(visaFile, mastercardFile, train), "train 2016-21"); //only 1 full report
	
	
	//Uses the same settings every year ->something to compare to
	WalkForwardParams control;
	
	control.refit = false;

	//3 years to learn + test 2020-2026
	WalkForwardParams refit;
	
	std::vector<std::pair<std::string, std::string>> pairs = {{visaFile, mastercardFile}, {xomFile, cvxFile}};
	
	for (const std::pair<std::string, std::string>& thisPair : pairs) {
		//fixed settings
		outputWalkForward(runWalkForward(thisPair.first, thisPair.second, config, control));
		outputWalkForward(runWalkForward(thisPair.first, thisPair.second, config, refit)); //re-fit everything
		outputWalkForward(runWalkForward(thisPair.first, thisPair.second, adaptive, refit)); //Re-fit but R's adaptive
	}
	
	//only the exit rule + stop change here
	std::cout << "\n=== exit design sensitivity (walk forward control, out of sample 2020-2026) ===\n";
	
	std::cout << "frozen = exits judged on the spread the trade entered on (final design), live-z = old exits\n";
	std::cout << "pair      exits    stopZ  trades     net   sharpe   maxDD\n";
	
	for (const std::pair<std::string, std::string>& thisPair : pairs) 
	{
		for (bool thisFrozen : {true, false}) { // true = final design
			for (double thisStopZ : {3.5, 6.0}) { //normal stop then a wide 1
				BacktestConfig variant = config;
				
				variant.trade.frozenExit = thisFrozen;
				variant.trade.stopZ = thisStopZ;
				Metrics metrics = runWalkForward(thisPair.first, thisPair.second, variant, control).oosMetrics;
				std::string exits = "live-z";
				if (thisFrozen) {
					exits = "frozen";
				}
				
				std::cout << std::left << std::setw(10) << (shortName(thisPair.first) + "/" + shortName(thisPair.second));
				std::cout << std::setw(9) << exits << std::setw(7) << thisStopZ << std::right;
				std::cout << std::fixed << std::setw(6) << metrics.trades << std::setprecision(0) << std::setw(8);
				std::cout << metrics.netPnl << std::setprecision(2) << std::setw(9) << metrics.sharpe;
				std::cout << std::setprecision(0) << std::setw(8) << metrics.maxDrawdown << "\n";
				std::cout << std::defaultfloat << std::setprecision(6); //put number format back to normal
			}
			
		}
		
	}
	
	return 0;
}

/**
 * Facts
 */

//"BackTester facts" -> main numbers for original pairs
static int runFacts(bool oldData) {
	ReportFiles files = reportFiles(oldData);
	
	//a pair + where its files are
	struct Pair {
		std::string name;
		std::string fileA;
		std::string fileB;
		bool bulk; //newer file-> needs start date
	};
	std::vector<Pair> pairs = {
			{"KO/PEP", files.cola, files.pepsi, !oldData},
			{"XOM/CVX", files.xom, files.cvx, !oldData},
			{"V/MA", files.visa, files.mastercard, !oldData},
			{"CUK/CCL", files.cuk, files.ccl, false}, //only in older files as its not listed anymore
	};
	
	//2 funds that're nearly identical-> only in newer files
	if (!oldData) {
		pairs.push_back({"SPY/IVV", "Data/Input/stooq/spy_Data.csv", "Data/Input/stooq/ivv_Data.csv", true});
	}
	
	std::cout << "pair      days   trace  critical  cointegrated  gate open   NIS fixed R  NIS adaptive R  innov. half-life (fixed -> adaptive)  frozen half-life (median)  most extreme z\n";
	for (const Pair& thisPair : pairs) { //every pair e.g KO/PEP
		BacktestConfig config;

		if (thisPair.bulk) {
			
			config.dataStart = files.dataStart;
		}
		BacktestResult fixedRun = runBacktest(thisPair.fileA, thisPair.fileB, config);
		BacktestConfig adaptiveConfig = config;
		adaptiveConfig.kalman.adaptiveR = true; //Only R's different
		BacktestResult adaptiveRun = runBacktest(thisPair.fileA, thisPair.fileB, adaptiveConfig);
		
		size_t gateDays = 0;
		size_t openDays = 0;
		for (const GateDay& thisGate : fixedRun.gates)
		{
			if (thisGate.hasEnoughHistory) //skip days b4 there's enough history
			{
				gateDays += 1;
				if (thisGate.johansenOK) {
					openDays += 1;
				}
			}
			
		}

		std::vector<double> frozenHalfLives;

		for (double halfLife : fixedRun.halfLife)
		{
			if (!std::isnan(halfLife) && halfLife > 0.0) {
				frozenHalfLives.push_back(halfLife);
			}
		}
		
		//sorted-> middle 1's the median
		std::sort(frozenHalfLives.begin(), frozenHalfLives.end());
		double extremeZ = 0;
		std::string extremeZDate;
		for (size_t index = 0; index < fixedRun.z.size(); index++) 
		{
			if (!std::isnan(fixedRun.z[index]) && std::abs(fixedRun.z[index]) > std::abs(extremeZ)) { //finds biggest z either way but keeps its sign
				extremeZ = fixedRun.z[index];
				extremeZDate = fixedRun.kalman.dates[index];
			}
			
		}
		
		//NIS skips the 1st 100 days as the filter's still settling
		std::string cointegrated = "no";
		
		if (fixedRun.johansen.isCointegrated) {
			cointegrated = "yes";
		}
		double gateOpen = 0.0;
		
		if (gateDays > 0) {
			gateOpen = 100.0 * (double)openDays / (double)gateDays;
		}
		double medianHalfLife = 0.0;

		if (!frozenHalfLives.empty()) 
		{
			medianHalfLife = frozenHalfLives[frozenHalfLives.size() / 2];
		} 
		std::cout << std::left << std::setw(9) << thisPair.name << std::right << std::fixed << std::setw(5);
		std::cout << fixedRun.bars.size() << std::setprecision(2) << std::setw(8) << fixedRun.johansen.trace0;
		std::cout << std::setw(10) << fixedRun.johansen.criticalValue << std::setw(14);
		std::cout << cointegrated << std::setprecision(0) << std::setw(10);

		std::cout << gateOpen << "%" << std::setprecision(3);
		std::cout << std::setw(14) << computeNIS(fixedRun.kalman, 100, fixedRun.kalman.spread.size()) << std::setw(16);
		std::cout << computeNIS(adaptiveRun.kalman, 100, adaptiveRun.kalman.spread.size()) << std::setprecision(2);
		std::cout << std::setw(22) << fixedRun.ou.halfLife << " -> " << adaptiveRun.ou.halfLife << std::setprecision(1);
		std::cout << std::setw(22) << medianHalfLife;
		std::cout << std::setprecision(1) << std::setw(14) << extremeZ << " on " << extremeZDate << "\n";
		std::cout << std::defaultfloat << std::setprecision(6); //put number format back to normal
	}
	
	std::cout << "\ngate open = share of days (after the 750-day warm-up) on which the rolling johansen gate is open.\n";
	std::cout << "NIS = mean of e^2/S from day 100 on, should be ~1. half-lives in trading days.\n";
	
	
	//prints how many of the trades ended each way 
	std::cout << "\nexits in the walk-forward control (2020-2026, stop 3.5): how many of each kind, and how many of them made money before costs\n";
	std::cout << "pair      exits     trades  targets (gross > 0)   stops (gross > 0)   timeouts\n";
	WalkForwardParams control;
	control.refit = false;

	for (const Pair& thisPair : pairs)
	{
		if (thisPair.name == "V/MA" || thisPair.name == "XOM/CVX") {  //only these 2

			for (bool thisFrozen : {true, false})
			{
				std::string exits = "live-z";
				if (thisFrozen) 
				{
					exits = "frozen";
				}
				BacktestConfig config;
				if (thisPair.bulk) {
					config.dataStart = files.dataStart;
				}
				
				config.trade.frozenExit = thisFrozen;
				WalkForwardResult walkForward = runWalkForward(thisPair.fileA, thisPair.fileB, config, control);
				size_t targets = 0;
				size_t targetWins = 0;
				size_t stops = 0;
				size_t stopWins = 0;
				size_t timeouts = 0;

				for (const PairTrade& thisTrade : walkForward.oosTrades) { //counts how each trade ended 
					if (thisTrade.exitReason == "target") {
						targets += 1;

						if (thisTrade.pnl > 0) //b4 costs
						{
							targetWins += 1;
						}
					}
					else if (thisTrade.exitReason == "stop") {
						stops += 1;
						
						if (thisTrade.pnl > 0) {
							stopWins += 1;
						}
					}
					else if (thisTrade.exitReason == "timeout") {
						timeouts += 1;
					}
				}
				
				std::cout << std::left << std::setw(10) << thisPair.name << std::setw(9) << exits;
				std::cout << std::right << std::setw(7) << walkForward.oosTrades.size() << std::setw(9) << targets << " (";
				std::cout << targetWins << ")" << std::setw(15) << stops << " (" << stopWins << ")" << std::setw(15);
				std::cout << timeouts << "\n";
			}
		}
	}
	
	return 0;
}

/**
 * Export
 */

//"BackTester export" -> saves runs for monte carlo
static int runExport(bool oldData) {
	ReportFiles files = reportFiles(oldData);
	std::string xomFile = files.xom;
	std::string cvxFile = files.cvx;
	std::string visaFile = files.visa;
	std::string mastercardFile = files.mastercard;
	std::string colaFile = files.cola;
	std::string pepsiFile = files.pepsi;
	std::string cukFile = files.cuk;
	std::string cclFile = files.ccl;
	std::string folder = "Data/Output/montecarlo/";
	BacktestConfig outOfSample;
	//same years as walk forward
	outOfSample.tradeFrom = "2020-01-01";
	outOfSample.dataStart = files.dataStart;
	
	//random prices w/gates off -> test should say theres no skill
	BacktestConfig noGates = outOfSample; 
	noGates.useGates = false;

	
	//A run that gets saved for Python
	struct ExportJob {
		std::string name;
		std::string fileA;
		std::string fileB;
		BacktestConfig config;
	};
	std::vector<ExportJob> jobs = {
			{"v_ma", visaFile, mastercardFile, outOfSample},
			{"xom_cvx", xomFile, cvxFile, outOfSample},
			{"cuk_ccl", cukFile, cclFile, outOfSample}, //Always older files
			{"cola_pepsi", colaFile, pepsiFile, outOfSample},
			{"syn_fast", "Data/Input/synthetic/syn_fast_a_Data.csv", "Data/Input/synthetic/syn_fast_b_Data.csv",
			outOfSample},  //Made so it works
			{"syn_indep", "Data/Input/synthetic/syn_indep_a_Data.csv", "Data/Input/synthetic/syn_indep_b_Data.csv",
			noGates}, //made  so it doesn't
		
	};
	
	for (const ExportJob& thisJob : jobs) {  //saves each run
		BacktestResult result = runBacktest(thisJob.fileA, thisJob.fileB, thisJob.config);
		
		//start of each file name
		exportRun(result, thisJob.config, folder + thisJob.name);
		std::cout << "exported " << thisJob.name << " -> " << result.trades.size() << " trades\n";
	}
	return 0;
}

/**
 * Batch + dump
 */
	
// Older version of batch -> 1 row for each pair
static int runBatch(const std::string& listFile, const std::string& resultsFile) {
	std::ifstream list(listFile);

	if (!list) {
		throw std::runtime_error("couldnt open pair list: " + listFile);
	}
	std::ofstream results(resultsFile);
	if (!results) { 
		throw std::runtime_error("couldnt write results: " + resultsFile);
	}
	
	//Prints enough digits that nothing's lost
	results << "label,trades,netPnl,sharpe,maxDrawdown,trace0,cointegrated,ouHalfLife\n" << std::setprecision(17);
	BacktestConfig config;
	std::string line;
	std::getline(list, line); // skip header
	size_t done = 0;
	
	while (std::getline(list, line)) { //every pair in the list
		if (!line.empty()) 
		{
			std::stringstream lineStream(line);
			std::string label;
			std::string fileA;
			std::string fileB;
			std::getline(lineStream, label, ',');
			std::getline(lineStream, fileA, ',');
			std::getline(lineStream, fileB, ',');
			
			BacktestResult result = runBacktest(fileA, fileB, config);
			results << label << "," << result.metrics.trades << "," << result.metrics.netPnl << "," << result.metrics.sharpe;
			results << "," << result.metrics.maxDrawdown << "," << result.johansen.trace0 << ",";
			results << (int)result.johansen.isCointegrated << "," << result.ou.halfLife << "\n";
			done += 1;
		}
		
	}
	
	std::cout << "batch: " << done << " pairs -> " << resultsFile << "\n";
	return 0;
	
}


//"BackTester dump"-> saves every trade so can check nothing's changed
static int runDump(const std::string& listFile, const std::string& outFile, const std::string& dataEnd) {
	std::ifstream list(listFile);
	if (!list) 
	{
		throw std::runtime_error("couldnt open pair list: " + listFile);
	}
	
	std::ofstream out(outFile);
	if (!out) {
		throw std::runtime_error("couldnt write: " + outFile);
		
	}
	
	out << std::setprecision(17);
	
	BacktestConfig config;
	
	
	
	//empty-> keep all days
	config.dataEnd = dataEnd;
	std::string line;
	std::getline(list, line); //skip header
	size_t done = 0;
	size_t failed = 0;
	
	while (std::getline(list, line)) {
		if (!line.empty()) {
			std::stringstream lineStream(line);
			std::string label;
			std::string fileA;
			std::string fileB;
			
			
			std::getline(lineStream, label, ',');
			std::getline(lineStream, fileA, ',');
			std::getline(lineStream, fileB, ',');
			try {
				BacktestResult result = runBacktest(fileA, fileB, config);
				//P row-> all of totals for a pair
				double sum = 0;
				double sumAbs = 0;
				double weighted = 0;
				
				for (size_t index = 0; index < result.dailyPnl.size(); index++) 
				{
					sum += result.dailyPnl[index];
					sumAbs += std::abs(result.dailyPnl[index]);
					
					//times by day so moving profit to another day changes it 
					weighted += result.dailyPnl[index] * (double)(index + 1);
				}
				
				out << "P," << label << "," << result.bars.size() << "," << result.trades.size() << "," << sum << ",";
				out << sumAbs << "," << weighted << "\n";

				for (const PairTrade& thisTrade : result.trades) { //T row-> a row for every trade
					out << "T," << label << "," << thisTrade.entryDate << "," << thisTrade.exitDate << "," << thisTrade.direction << ",";
					out << thisTrade.zEntry << "," << thisTrade.zExit << "," << thisTrade.pnl << "," << thisTrade.cost << ",";
					out << thisTrade.netPnl << "," << thisTrade.entryNotional << "," << thisTrade.holdingDays << "," << thisTrade.exitReason;
					out << "\n";
				}
			}
			catch (const std::exception& error) {
				out << "E," << label << "," << error.what() << "\n"; //1 bad pair can't stop the rest
				failed += 1;
			}

			done += 1;
		}
	}
	std::cout << "dump: " << done << " pairs (" << failed << " threw) -> " << outFile << "\n";
	
	return 0;
}


/**
 * Trace
 */

//options that can be changed for a trace
struct TraceOptions 
{
	FillModel fill = FillModel::NextOpen;
	double rebase = 100.0; //both prices start at this
	
};

//Turns the arguments of a trace into options 
static TraceOptions parseTraceOptions(int argc, char* argv[]) {
	TraceOptions options;
	
	for (int index = 5; index < argc; index++) { //1st 4 are files + name
		std::string arg = argv[index];
		
		if (arg == "--fill" && index + 1 < argc) {
			index += 1;
			if (std::string(argv[index]) == "close") {
				options.fill = FillModel::SameClose;
			}
			else { //Open's normal 1
				options.fill = FillModel::NextOpen;
			}
		} else if (arg == "--rebase" && index + 1 < argc) {
			index += 1;
			options.rebase = std::stod(argv[index]);
		}
	}
	return options;
	
}

//runs a pair + keeps what happened on every day
static std::vector<EngineTrade> runTraceEngine(const PairData& data, const TraceOptions& options, std::vector<TraceRow>& rows) {
	BacktestConfig baseConfig{};
	EngineConfig engineConfig = legacyEngineConfig(baseConfig);
	
	engineConfig.fill = options.fill;
	engineConfig.rebase = options.rebase;
	
	//Leaves last trade open
	engineConfig.forceCloseAtEnd = false;
	engineConfig.legacyNanSkip = false;
	PairEngine engine(engineConfig);
	int signal = engine.addKalmanSignal(baseConfig.kalman, baseConfig.zWindow);
	StrategyConfig strategyConfig = legacyStrategyConfig(baseConfig);
	//hedge has to  be between 0.25 + 4
	strategyConfig.minBeta = 0.25;
	strategyConfig.maxBeta = 4.0;
	

	engine.addRun(signal, strategyConfig);
	engine.traceSignal(signal, &rows);

	for (size_t day = 0; day < data.n; day++) { //gives the engine 1 day at a time 
		engine.onBar(barAt(data, day));
		
		if (engine.candidateCount())  //allow every trade 
		{
			engine.approveAll();
		}
	}
	engine.finish();
	return std::move(engine.trades);
	
}

//saves a row for every day to a CSV
static void writeTraceBars(const std::string& prefix, const PairData& data, const std::vector<TraceRow>& rows) 
{
	std::ofstream barsFile(prefix + "_bars.csv");
	if (!barsFile) {
		throw std::runtime_error("couldnt write " + prefix + "_bars.csv");
	}

	//a blank means that there wasn't a value on that day
	barsFile << "bar,date,openA,openB,closeA,closeB,lnA,lnB,alpha,beta,spread,z,zMean,zSd,johansenOK,gateMeanReverting,gateHalfLife,frozenHalfLife,sigma\n";
	barsFile << std::setprecision(17);
	
	for (const TraceRow& row : rows) { //a row for every day
		barsFile << row.bar << "," << dateToString(row.date) << ",";
		
		if (data.openA[row.bar] == data.openA[row.bar]) { //NaN's the only value that isnt equal to itself
			barsFile << data.openA[row.bar];
		}
		
		barsFile << ",";
		if (data.openB[row.bar] == data.openB[row.bar]) {
			barsFile << data.openB[row.bar];
		}
		
		barsFile << "," << data.closeA[row.bar] << "," << data.closeB[row.bar] << "," << row.lnA << "," << row.lnB;
		barsFile << "," << row.alpha << "," << row.beta << "," << row.spread << ",";
		if (row.hasZ) {
			barsFile << row.z << "," << row.zMean << "," << row.zSd;
		}
		else { //leave 3 blank
			barsFile << ",,";
		}
		barsFile << "," << (int)row.johansenOK << ",";
		
		if (row.hasGate) {
			barsFile << (int)row.gateMeanReverting << "," << row.gateHalfLife;
		}
		else //Leave 2 blank
		{
			barsFile << ",";
		}
		barsFile << ",";

		if (row.hasFrozenHalfLife) {
			barsFile << row.frozenHalfLife;
		}
		barsFile << "," << row.sigma << "\n";
	}
	
}

//saves a row for every trade to a CSV
static void writeTraceTrades(const std::string& prefix, const std::vector<EngineTrade>& engineTrades) 
{
	std::ofstream tradesFile(prefix + "_trades.csv");
	
	if (!tradesFile) {
		throw std::runtime_error("couldnt write " + prefix + "_trades.csv");
		
	}

	//signalBar = day it was decided, entryBar = day it was bought
	tradesFile << "signalBar,entryBar,exitBar,direction,zEntry,zExit,sharesA,sharesB,entryPriceA,entryPriceB,exitPriceA,exitPriceB,pnl,cost,exitReason\n";
	tradesFile << std::setprecision(17);
	for (const EngineTrade& trade : engineTrades) 
	{
		tradesFile << trade.signalBar << "," << trade.entryBar << "," << trade.exitBar << "," << trade.direction << ",";
		tradesFile << trade.zEntry << "," << trade.zExit << "," << trade.sharesA << "," << trade.sharesB << ",";
		tradesFile << trade.entryPriceA << "," << trade.entryPriceB << "," << trade.exitPriceA << ",";
		tradesFile << trade.exitPriceB << "," << trade.pnl << "," << trade.cost << "," << exitReasonName(trade.reason);
		tradesFile << "\n";
	}
}


//"BackTester trace"-> saves everything it saw so Python can check it
static int runTrace(int argc, char* argv[]) {
	if (argc < 5) {
		throw std::runtime_error("usage: BackTester trace <fileA> <fileB> <outPrefix> [--fill open|close] [--rebase X]");
	}
	
	TraceOptions options = parseTraceOptions(argc, argv);
	Series seriesA = loadSeries(argv[2]);
	Series seriesB = loadSeries(argv[3]);
	PairData data;
	alignPair(seriesA, seriesB, data);
	
	std::vector<TraceRow> rows;
	std::vector<EngineTrade> trades = runTraceEngine(data, options, rows);

	std::string prefix = argv[4];
	writeTraceBars(prefix, data, rows);
	writeTraceTrades(prefix, trades);
	std::cout << "trace: " << rows.size() << " bars, " << trades.size() << " trades -> " << prefix;
	std::cout << "_bars.csv, _trades.csv\n";
	return 0;
}
	
/**
 * Arguments
 */
	
//removes a flag + returns true if it was there
static bool stripFlag(int& argc, char* argv[], const std::string& flag) {
	bool found = false;
	int kept = 0;
	for (int index = 0; index < argc; index++) { //every argument
		if (index > 0 && std::string(argv[index]) == flag) { //0's the program itself
			found = true;
			
		}
		else { //move the rest down
			argv[kept] = argv[index];
			kept += 1;
		}
	}
	
	argc = kept;
	return found;
	
}

//opens the hidden years if user asked to
static void unsealIfAsked(int& argc, char* argv[])
{
	//Saves full command as the flag's about to be taken out
	std::string commandLine;

	for (int index = 0; index < argc; index++) // joins every argument together
	{
		if (index > 0) {
			commandLine += " ";
		}
		commandLine += argv[index];
	}
	bool unseal = stripFlag(argc, argv, "--unseal-holdout");
	
	//list of pairs goes in the log too
	std::string pairList = "";
	
	if (argc > 2 && std::string(argv[2]).find(".csv") != std::string::npos) 
	{
		pairList = argv[2];
	}
	
	if (unseal) {
		unsealHoldout(commandLine, pairList);
	}
}

//Turns arguments of a batch into options
static int runBatchCommand(int argc, char* argv[]) {
	if (argc < 4) {
		throw std::runtime_error("usage: BackTester batch <pairList.csv> <results.csv> [--threads N] [--legacy]");
	}
	unsigned threads = 0;//0 -> use them all
	bool legacy = false;
	for (int index = 4; index < argc; index++)
	{
		std::string arg = argv[index];
		
		if (arg == "--threads" && index + 1 < argc) {
			index += 1;
			threads = (unsigned)std::stoul(argv[index]);
		} else if (arg == "--legacy") {
			legacy = true;
		}
	}
	if (legacy) 
	{
		return runBatch(argv[2], argv[3]);
	}
	
	return runBatchEngine(argv[2], argv[3], threads);
	
} 

// turns arguments of a dump into options
static int runDumpCommand(int argc, char* argv[]) {
	if (argc < 4) {
		throw std::runtime_error("usage: BackTester dump <pairList.csv> <out.csv> [--end YYYY-MM-DD]");
	}
	std::string dataEnd;
	for (int index = 4; index + 1 < argc; index++) //needs a date after it
	{
		if (std::string(argv[index]) == "--end") { 
			dataEnd = argv[index + 1];
		}
	}
	return runDump(argv[2], argv[3], dataEnd);
}

//Turns arguments of a verify into options
static int runVerifyCommand(int argc, char* argv[]) {
	
	if (argc < 3) {
		throw std::runtime_error("usage: BackTester verify <pairList.csv> [--all] [--threads N] [--wf-years FIRST LAST]");
	}
	
	bool all = false; //true-> does every check
	unsigned threads = 0;
	int firstYear = 2020;
	int lastYear = 2026;
	
	for (int index = 3; index < argc; index++) {  //every option after the list
		std::string arg = argv[index];

		if (arg == "--all") 
		{
			all = true;

		}
		else if (arg == "--threads" && index + 1 < argc) {
			index += 1;
			threads = (unsigned)std::stoul(argv[index]);
		}
		else if (arg == "--wf-years" && index + 2 < argc) { //needs 2 values
			firstYear = std::stoi(argv[index + 1]);
			lastYear = std::stoi(argv[index + 2]);

			
			//skip both years
			index += 2;
		}

	}
	
	return runVerify(argv[2], all, threads, firstYear, lastYear);
}

//turns arguments of a bench into options
static int runBenchCommand(int argc, char* argv[]) {
	if (argc < 3) {
		throw std::runtime_error("usage: BackTester bench <pairList.csv> [--threads N] [--runs R] [--legacy]");
	}
	
	unsigned threads = 0;
	int runs = 9; //odd ->theres a middle 1
	bool legacy = false;
	for (int index = 3; index < argc; index++)
	{
		std::string arg = argv[index];
		if (arg == "--threads" && index + 1 < argc) {
			index += 1;
			threads = (unsigned)std::stoul(argv[index]);
			
		}
		else if (arg == "--runs" && index + 1 < argc) {
			index += 1;
			runs = std::stoi(argv[index]);
		}
		else if (arg == "--legacy") {
			legacy = true;
		}
	}
	return runBench(argv[2], threads, runs, legacy);
}

//picks which command to run
int main(int argc, char* argv[]) {
	try 
	{
		//only way to see hidden years -> taken out here so nothing else has to know
		unsealIfAsked(argc, argv);
		
		
		//If this flag's there -> uses the older files
		bool oldData = stripFlag(argc, argv, "--old-data");
		std::string mode = "";
		
		if (argc > 1) {
			mode = argv[1];
		}
		
		if (mode.empty()) { //no arguments
			return runAll(oldData);
		}
		if (mode == "export") { 
			return runExport(oldData);
		}

		if (mode == "facts") {
			return runFacts(oldData);
		}
		if (mode == "batch") {
			return runBatchCommand(argc, argv);
		}

		if (mode == "dump") {
			return runDumpCommand(argc, argv);
			
		}
		if (mode == "verify") {
			return runVerifyCommand(argc, argv);
		}
		
		if (mode == "bench") 
		{
			return runBenchCommand(argc, argv);
		}

		if (mode == "walkforward") {
			return runWalkForwardCommand(argc, argv);
		}
		if (mode == "trace") {
			return runTrace(argc, argv);
		}
		
		throw std::runtime_error("unknown mode \"" + mode + "\" -> run with no argument, or: export, facts, batch, dump, verify, bench, walkforward, trace");
	}
	catch (const std::exception& error) { //something went wrong e.g a file's missing
		std::cout << std::flush; // So anything b4 error still shows
		std::cerr << "\nerror: " << error.what() << "\n";
		
		return 1;
	}
}
