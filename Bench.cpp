#include "Bench.h"
#include "Backtest.h"
#include "Cointegration.h"
#include "Engine.h"
#include "Market.h"
#include "Metrics.h"
#include "Signals.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
//works out how many seconds its been since start
double secondsSince(std::chrono::steady_clock::time_point start) { 
	return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

// Asks the computer for its name -> only works on a mac
//gets a name of this computer's cpu
std::string cpuName() {
	std::string name;
	std::FILE* pipe = popen("sysctl -n machdep.cpu.brand_string 2>/dev/null", "r");
	if (pipe) {
		char buffer[256];

		while (std::fgets(buffer, sizeof(buffer), pipe)) {   //until there's nothing left to read
			name += buffer;
		}
		pclose(pipe);
	}

	while (!name.empty() && (name.back() == '\n' || name.back() == '\r')) { //Take off newline at the end
		name.pop_back();
	}
	
	if (name.empty()) {
		return "unknown cpu";
	}
	return name;
}

//What came out of a pair
struct PairOutcome {
	
	
	size_t bars = 0;
	size_t trades = 0; //days
	double net = 0; //total profit
	Metrics metrics{};
};

//does everything for a pair -> prices, trades + stats
PairOutcome runOne(const Market& market, const PairSpec& spec, const BacktestConfig& config) {
	PairData data;
	alignPair(market.series(spec.fileA), market.series(spec.fileB), data);
	PairOutcome outcome;
	outcome.bars = data.n;
	if (data.n < 2) { //Too short to run
		return outcome;
	}
	
	EngineRunResult run = runPairEngine(data, config);
	std::vector<PairTrade> trades;
	trades.reserve(run.trades.size());
	for (const EngineTrade& trade : run.trades) {   //every finished trade
		// metrics needs the older type of trade
		trades.push_back(toPairTrade(trade));
		outcome.net += trade.netPnl;
		
	}
	outcome.trades = trades.size();
	outcome.metrics = computeMetrics(trades, run.dailyPnl);
	
	return outcome;
	
}

// How long something took
struct Timing {

	
	double median = 0; //all in seconds
	double fastest = 0;
	double slowest = 0;
};

//Finds median, fastest + slowest of a list of times
Timing summarise(std::vector<double> seconds) {
	std::sort(seconds.begin(), seconds.end());
	Timing timing;
	
	timing.fastest = seconds.front();
	timing.slowest = seconds.back();
	size_t count = seconds.size();
	
	//An even no. of times-> uses an average of the middle 2
	if (count % 2) {
		timing.median = seconds[count / 2];
	} else {
		
		timing.median = 0.5 * (seconds[count / 2 - 1] + seconds[count / 2]);
	}
	return timing;
	
}

//Times reading every file w/1 thread + then w/all
void timeLoads(const std::vector<PairSpec>& specs, unsigned threads, int runs, std::vector<double>& loadOne, std::vector<double>& loadMany) {
	for (int run = 0; run < std::min(runs, 3); run++) { //3 times max
		{
			Market market;
			std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
			market.load(specs, 0, 1);
			loadOne.push_back(secondsSince(start));
		}
		{
			Market market;
			std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
			market.load(specs, 0, threads);
			loadMany.push_back(secondsSince(start));
		}
	}
	
}

//what every run of an engine should add up to
struct EngineTotals
{
	size_t bars = 0;
	size_t trades = 0;
	double net = 0;
};
	
//times engine -> every run must give same answer
EngineTotals timeEngine(const Market& market, const std::vector<PairSpec>& specs, const BacktestConfig& config, unsigned threads, int runs, std::vector<double>& oneThread, std::vector<double>& manyThreads) 
{ 
	std::vector<PairOutcome> outcomes(specs.size());
	size_t bars = 0;
	size_t trades = 0;
	double net = 0;
	
	for (int run = 0; run < runs; run++) { //run it a few times
		for (unsigned threadCount : {1u,threads}) 
		{
			std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
			parallelFor(specs.size(), threadCount, [&](size_t k) {
				outcomes[k] = runOne(market, specs[k], config);
			});
			double elapsed = secondsSince(start);
			
			if (threadCount == 1)
			{ 
				oneThread.push_back(elapsed);
			}
			else { //Used more than 1 thread
				manyThreads.push_back(elapsed);
			}
			
			//added in the same order every time-> totals always match exactly
			size_t barSum = 0;
			size_t tradeSum = 0;
			double netSum = 0;

			for (const PairOutcome& outcome : outcomes) { //add up all of the pairs
				barSum += outcome.bars;
				tradeSum += outcome.trades;
				netSum += outcome.net;
				
			}
			
			if (run == 0 && threadCount == 1) { //1st run-> rest have to match it
				bars = barSum;
				trades = tradeSum;
				net = netSum;
			}
			else if (barSum != bars || tradeSum != trades || netSum != net) {
				throw std::runtime_error("bench: results changed between runs/thread counts -> not deterministic");
			}
			
		}
	} 

	return EngineTotals{bars, trades, net};
}


// prints 1 timing + how many days a second that is
void printLine(const std::string& name, const Timing& timing, size_t bars) {
	std::cout << std::left << std::setw(34) << name << std::right << std::setprecision(4) << timing.median << " s (";
	std::cout << timing.fastest << "-" << timing.slowest << ")  -> " << std::setprecision(0);
	std::cout << (double)bars / timing.median << " pair-bars/s\n";
}

}
	
// "BackTester bench" -> how fast everything is
int runBench(const std::string& listFile, unsigned threads, int runs, bool withLegacy) {
	if (threads == 0) { //0 -> use them all
		threads = hardwareThreads();
	}
	
	if (runs < 1) {
		runs = 1;
	}
	
	std::vector<PairSpec> specs = readPairList(listFile);
	BacktestConfig config{}; //normal settings
	
	//1-> time how long it takes to read every file
	std::vector<double> loadOne;
	std::vector<double> loadMany;
	Market market;
	
	timeLoads(specs, threads, runs, loadOne, loadMany);
	
	
	market.load(specs, 0, threads);

	
	//2 -> time engine w/1 thread + then w/all of them
	std::vector<double> oneThread;
	std::vector<double> manyThreads;
	EngineTotals totals = timeEngine(market, specs, config, threads, runs, oneThread, manyThreads);
	size_t bars = totals.bars;
	size_t trades = totals.trades;
	double net = totals.net;
	Timing engineOne = summarise(oneThread);
	Timing engineMany = summarise(manyThreads);
	Timing loadOneTiming = summarise(loadOne);
	Timing loadManyTiming = summarise(loadMany);

	std::cout << std::fixed;
	std::cout << "bench: " << specs.size() << " pairs, " << bars << " pair-bars, " << trades << " trades, net $";
	std::cout << std::setprecision(2) << net << " (same in every run)\n";
	std::cout << "cpu: " << cpuName() << ", " << hardwareThreads() << " hardware threads. build: ";
#ifdef NDEBUG
	std::cout << "Release (-O3)";
#else
	std::cout << "not optimised";
#endif
	std::cout << ". runs: " << runs << " (median, fastest-slowest)\n";
	std::cout << std::setprecision(4) << "load csv   (" << market.tickers() << " tickers, " << market.rows();
	std::cout << " rows): 1 thread " << loadOneTiming.median << " s, " << threads << " threads ";
	std::cout << loadManyTiming.median << " s\n";
	printLine("engine, 1 thread:", engineOne, bars);
	printLine("engine, " + std::to_string(threads) + " threads:", engineMany, bars);
	
	//adds time of reading files on to the engine's
	Timing endToEndOne = engineOne;
	Timing endToEndMany = engineMany;

	endToEndOne.median += loadOneTiming.median;
	endToEndOne.fastest += loadOneTiming.fastest;
	endToEndOne.slowest += loadOneTiming.slowest;
	endToEndMany.median += loadManyTiming.median;
	endToEndMany.fastest += loadManyTiming.fastest;
	endToEndMany.slowest += loadManyTiming.slowest;
	printLine("incl. reading files, 1 thread:", endToEndOne,bars);
	printLine("incl. reading files, " + std::to_string(threads) + " threads:", endToEndMany, bars);
	
	if (withLegacy)
	{
		//times the older version as well -> shows how much faster this is
		std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
		size_t legacyTrades = 0;
		double legacyNet = 0;
		
		for (const PairSpec& thisSpec : specs) { //every pair in the list
			BacktestResult result = runBacktest(thisSpec.fileA, thisSpec.fileB, config);
			legacyTrades += result.trades.size();

			for (const PairTrade& thisTrade : result.trades) {
				legacyNet += thisTrade.netPnl;
			}

		}
		
		double elapsed = secondsSince(start);
		
		//uses the same no. of days as engine-> a fair comparison
		std::cout << std::left << std::setw(34) << "legacy pipeline, 1 thread:" << std::right << std::setprecision(4);
		std::cout << elapsed << " s  -> " << std::setprecision(0) << (double)bars / elapsed << " pair-bars/s   (";
		std::cout << legacyTrades << " trades, net $" << std::setprecision(2) << legacyNet << ")\n";
	}
	std::cout << std::defaultfloat << std::setprecision(6); //put number format back to normal
	
	return 0;
}

//"BackTester batch"-> runs every pair in a list + saves 1 row each
int runBatchEngine(const std::string& listFile, const std::string& resultsFile, unsigned threads) {
	std::vector<PairSpec> specs = readPairList(listFile);
	Market market;
	market.load(specs, 0, threads);
	BacktestConfig config{}; //Normal settings
	
	//a row in the results file 
	struct Row {
		PairOutcome outcome;
		double trace0 = 0;
		double halfLife = 0;
		bool cointegrated = false;
		std::string error; // empty-> it worked
	};
	
	std::vector<Row> rows(specs.size());
	parallelFor(specs.size(), threads, [&](size_t k) {
		
		//Each pair only writes to its own row ->threads can't clash
		try {
			rows[k].outcome = runOne(market, specs[k], config);
			
			//2 extra tests that use all of the days
			PairData data;
			
			alignPair(market.series(specs[k].fileA), market.series(specs[k].fileB), data);
			JohansenResult johansen = johansenExact(data.lnA, data.lnB, data.n);
			rows[k].trace0 = johansen.trace0;
			rows[k].cointegrated = johansen.isCointegrated;
			KalmanFilter filter = initialiseKalman(data.lnA[0], data.lnB[0], config.kalman);
			std::vector<double> spread;
			spread.reserve(data.n);
			for (size_t day = 1; day < data.n; day++) { //1st day only sets up filter
				spread.push_back(kalmanStep(filter, data.lnA[day], data.lnB[day]).innovation);
			}
			rows[k].halfLife = fitOU(spread, 0, spread.size()).halfLife;
		}
		catch (const std::exception& error) //1 bad pair can't stop rest
		{
			rows[k].error = error.what();
		}
	});
	
	std::ofstream results(resultsFile);
	
	if (!results) {
		throw std::runtime_error("couldnt write results: " + resultsFile);
	}
	//prints enough  digits that nothing's lost
	results << "label,trades,netPnl,sharpe,maxDrawdown,trace0,cointegrated,ouHalfLife\n" << std::setprecision(17);
	size_t failed = 0;

	for (size_t k = 0; k < specs.size(); k++) { //a row for every pair
		
		const Row& row = rows[k];
		if (!row.error.empty()) {
			failed += 1;
			std::cerr << "batch: " << specs[k].label << " skipped -> " << row.error << "\n";
		}
		else 
		{
			results << specs[k].label << "," << row.outcome.metrics.trades << "," << row.outcome.metrics.netPnl << ",";
			results << row.outcome.metrics.sharpe << "," << row.outcome.metrics.maxDrawdown << "," << row.trace0 << ",";
			results << (int)row.cointegrated << "," << row.halfLife << "\n"; //1 = true
		}
	}
	std::cout << "batch: " << specs.size() - failed << " pairs -> " << resultsFile;

	if (failed)
	{ 
		std::cout << " (" << failed << " skipped, see above)";
	}
	std::cout << "\n";
	return 0;
}
