#include "Verify.h"
#include "Backtest.h"
#include "DataLoader.h"
#include "Engine.h"
#include "Filters.h"
#include "Market.h"
#include "Screen.h"
#include "Signals.h"
#include "Trading.h"
#include "WalkForward.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

//"BackTester verify" ->checks new engine gives same answers as the older 1 + can't see the future
	
static const double TOLERANCE = 1e-9; //biggest difference allowed
namespace {

//counts how much of it matched
struct Tally 
{
	size_t runs = 0;
	size_t runsIdentical = 0;
	size_t runsBitIdentical = 0;  //Exactly the same
	size_t trades = 0;
	size_t tradeCountMismatches = 0;
	size_t fieldMismatches = 0;
	size_t dailyMismatches = 0;
	double maxTradeDiff = 0;
	double maxDailyDiff = 0; //biggest  difference seen
	
	

	// adds the counts of another pair on to this 
	void add(const Tally& other) 
	{
		runs += other.runs;
		runsIdentical += other.runsIdentical;
		runsBitIdentical += other.runsBitIdentical;

		trades += other.trades;
		tradeCountMismatches += other.tradeCountMismatches;
		fieldMismatches += other.fieldMismatches;
		dailyMismatches += other.dailyMismatches;
		maxTradeDiff = std::max(maxTradeDiff, other.maxTradeDiff);
		maxDailyDiff = std::max(maxDailyDiff, other.maxDailyDiff);
	}
	
	//true if there wasnt anything different
	bool clean() const {
		return (tradeCountMismatches == 0 && fieldMismatches == 0 && dailyMismatches == 0);
	}
};

//results of every check on a pair
struct PairReport {
	std::string error; //empty-> it worked
	Tally single;
	Tally variants;
	Tally walkForward;
	Tally staticRun;
	size_t gateTests = 0;
	size_t gateExact = 0;
	size_t gateMismatches = 0;
	double gateWorstGap = 0; //share of critical value
	size_t cuts = 0;
	size_t cutMismatchesClose = 0;
	
	
	//anything that changed when later days were taken away
	size_t cutMismatchesOpen = 0;
	
	size_t bars = 0;
	size_t pricesChecked = 0;
	size_t priceMismatches = 0;
};


//checks every bit is the same (normal == says NaN isn't equal  to NaN)
bool sameBits(double first, double second) {
	return std::memcmp(&first, &second, sizeof(double)) == 0;
	
}

//checks if 2 numbers are close enough (both NaN counts as the same)
bool closeEnough(double first, double second, double& worst, bool& bitIdentical) {
	if (!sameBits(first, second)) {
		bitIdentical = false;
	}
	if (std::isnan(first) && std::isnan(second)) 
	{
		return true;
	}
	
	double diff = std::abs(first - second); //only 1 is NaN -> fails check below
	
	if (diff > worst) {
		worst = diff;
	}
	return diff <= TOLERANCE;
}

//compares each trade from both of the engines
void compareRun(const std::vector<PairTrade>& legacy, const std::vector<double>& legacyDaily, const std::vector<EngineTrade>& engine, const std::vector<double>& engineDaily, Tally& tally)
{
	tally.runs += 1;
	tally.trades += legacy.size();
	bool ok = true;
	bool bitIdentical = true;
	if (legacy.size() != engine.size()) 
	{
		tally.tradeCountMismatches += 1;
		ok = false;
	} else { //Same no. of  trades -> check each 1
		for (size_t count = 0; count < legacy.size(); count++) { //compares each trade w/the other engine's
			const PairTrade& legacyTrade = legacy[count];
			PairTrade engineTrade = toPairTrade(engine[count]);
			bool same = legacyTrade.entryDate == engineTrade.entryDate && legacyTrade.exitDate == engineTrade.exitDate && legacyTrade.direction == engineTrade.direction && legacyTrade.holdingDays == engineTrade.holdingDays &&
					legacyTrade.exitReason == engineTrade.exitReason;
			
			//closeEnough goes 1st so it always runs + biggest difference is kept
			same = closeEnough(legacyTrade.zEntry, engineTrade.zEntry, tally.maxTradeDiff, bitIdentical) && same;
			same = closeEnough(legacyTrade.zExit, engineTrade.zExit, tally.maxTradeDiff, bitIdentical) && same;
			same = closeEnough(legacyTrade.pnl, engineTrade.pnl, tally.maxTradeDiff, bitIdentical) && same;
			same = closeEnough(legacyTrade.cost, engineTrade.cost, tally.maxTradeDiff, bitIdentical) && same;
			same = closeEnough(legacyTrade.netPnl, engineTrade.netPnl, tally.maxTradeDiff, bitIdentical) && same;
			same = closeEnough(legacyTrade.entryNotional, engineTrade.entryNotional, tally.maxTradeDiff, bitIdentical) && same;
			if (!same) {
				tally.fieldMismatches += 1;
				ok = false;
			}
		}
		
	}
	
	if (legacyDaily.size() != engineDaily.size())
	{
		tally.dailyMismatches += 1;
		ok = false;
	}
	else {
		for (size_t index = 0; index < legacyDaily.size(); index++) 
		{
			if (!closeEnough(legacyDaily[index], engineDaily[index],tally.maxDailyDiff, bitIdentical)) {
				tally.dailyMismatches += 1;
				ok = false;
			}
		}
	}
	if (ok) {
		tally.runsIdentical += 1;
	}
	if (ok && bitIdentical) 
	{
		tally.runsBitIdentical += 1;
	}
	
}

//makes a list of other settings to check as well
std::vector<BacktestConfig> variantConfigs() {
	std::vector<BacktestConfig> variants;
	BacktestConfig base{};
	BacktestConfig train = base; // only the years used for training
	
	train.tradeUntil = "2021-12-31";
	variants.push_back(train);
	
	BacktestConfig test = base; //only years used  for testing
	test.tradeFrom = "2022-01-01";
	variants.push_back(test);
	
	BacktestConfig monteCarlo = base; //same dates that the monte carlo uses
	monteCarlo.tradeFrom = "2020-01-01";
	variants.push_back(monteCarlo);
	BacktestConfig adaptive = base;
	

	adaptive.kalman.adaptiveR = true;
	variants.push_back(adaptive);
	
	BacktestConfig wideStop = base;
	wideStop.trade.stopZ = 6.0;
	
	variants.push_back(wideStop);
	BacktestConfig liveExit = base; //uses the older type of exits
	liveExit.trade.frozenExit = false;
	variants.push_back(liveExit);

	//uses the older type of exits + a wide stop 
	BacktestConfig liveWide = base;
	liveWide.trade.frozenExit = false;
	
	liveWide.trade.stopZ = 6.0;
	variants.push_back(liveWide);
	BacktestConfig noGates = base;
	noGates.useGates = false;
	noGates.tradeFrom = "2020-01-01";
	variants.push_back(noGates);
	
	//a cheaper cost + a shorter window 
	BacktestConfig cheap = base;
	cheap.trade.costBps = 0.0002;
	cheap.zWindow = 40;
	variants.push_back(cheap);

	BacktestConfig noTimeout = base;
	noTimeout.trade.timeoutHalfLives = 0.0;
	noTimeout.trade.exitZ = 0.5;
	variants.push_back(noTimeout);
	
	return variants;
}

//what came out of the new engine
struct EngineRun {
	std::vector<EngineTrade> trades;
	
	std::vector<double> daily;

};


//runs the engine on only the 1st few days
EngineRun runEngineUpTo(const PairData& data, size_t bars, FillModel fill) {
	BacktestConfig config{};
	EngineConfig engineConfig = legacyEngineConfig(config);
	engineConfig.fill = fill;
	engineConfig.forceCloseAtEnd = false; // leaves last trade open
	PairEngine engine(engineConfig);
	int signal = engine.addKalmanSignal(config.kalman, config.zWindow);

	
	engine.addRun(signal, legacyStrategyConfig(config));
	for (size_t day = 0; day < bars; day++) //gives the engine 1 day at a time
	{
		engine.onBar(barAt(data, day));
		
		if (engine.candidateCount()) { //nothing to say no so allow every trade
			engine.approveAll();
		}
	}
	engine.finish();
	EngineRun result;
	
	result.trades = std::move(engine.trades);
	result.daily = std::move(engine.dailyPnl);
	return result;
}

//stops a run early + checks that nothing earlier changed
size_t truncationMismatches(const PairData& data, const EngineRun& full, FillModel fill, size_t cut) 
{
	EngineRun partial = runEngineUpTo(data, cut, fill);
	size_t mismatches = 0;
	size_t closedInFull = 0;
	
	for (const EngineTrade& thisTrade : full.trades) 
	{
		if (thisTrade.exitBar < cut) { //trade was finished by then
			closedInFull += 1;
			
		}
	}
	if (partial.trades.size() != closedInFull) 
	{
		mismatches += 1;
	}
	for (size_t count = 0; count < partial.trades.size() && count < full.trades.size(); count++) 
	{
		const EngineTrade& partTrade = partial.trades[count];
		const EngineTrade& fullTrade = full.trades[count];
		
		if (partTrade.entryBar != fullTrade.entryBar || partTrade.exitBar != fullTrade.exitBar || partTrade.direction != fullTrade.direction || partTrade.reason != fullTrade.reason ||
				!sameBits(partTrade.pnl, fullTrade.pnl) || !sameBits(partTrade.cost, fullTrade.cost) || !sameBits(partTrade.zEntry, fullTrade.zEntry) || !sameBits(partTrade.zExit, fullTrade.zExit)) {
			mismatches += 1;
		}
	}
	if (partial.daily.size() != cut - 1) //1st day has no profit
	{
		mismatches += 1;
		
	}

	for (size_t index = 0; index < partial.daily.size() && index < full.daily.size(); index++) 
	{
		if (!sameBits(partial.daily[index], full.daily[index])) {
			mismatches += 1;
		}
	}
	return mismatches;
}

//makes a random number -> same ones every time
unsigned long long nextRandom(unsigned long long& state) {
	state ^= state << 13;
	state ^= state >> 7;
	state ^= state << 17;
	return state;
}


//true if the 1st trade's from an earlier year -> used to sort
bool earlierYear(const EngineTrade& first, const EngineTrade& second) {
	return (first.run < second.run);
}
	
//runs a walk forward w/a strategy for each test year
EngineRun engineWalkForward(const PairData& data, const BacktestConfig& base, const WalkForwardParams& walkForward) {
	PairEngine engine(legacyEngineConfig(base));
	int signal = engine.addKalmanSignal(base.kalman, base.zWindow);
	for (int year = walkForward.firstTestYear; year <= walkForward.lastTestYear; year++) { //a strategy for every test year
		BacktestConfig fold = base;
		fold.tradeFrom = std::to_string(year) + "-01-01";
		fold.tradeUntil = std::to_string(year) + "-12-31";
		engine.addRun(signal,legacyStrategyConfig(fold));
	}
	
	for (size_t day = 0; day < data.n; day++) {
		engine.onBar(barAt(data, day));

		if (engine.candidateCount()) 
		{
			engine.approveAll();
		}
	}
	engine.finish();
	EngineRun result;
	result.trades = std::move(engine.trades);
	
	//sort by year as that's how the older 1 has them
	std::stable_sort(result.trades.begin(), result.trades.end(), earlierYear);
	result.daily = std::move(engine.dailyPnl);
	return result;
}

	
//What came out of the older code
struct LegacyStatic {

	std::vector<PairTrade> trades;
	std::vector<double> daily;
};

//runs a fixed hedge using only the older code
LegacyStatic legacyStaticRun(const std::vector<AlignedBar>& bars, double alpha, double beta, const BacktestConfig& config)
{
	KalmanOutput kalman;
	for (size_t day = 1; day < bars.size(); day++) //1st day has no spread
	{
		kalman.dates.push_back(bars[day].date);
		kalman.alphaPrior.push_back(alpha);
		kalman.betaPrior.push_back(beta);
		kalman.beta.push_back(beta); // never changes
		kalman.spread.push_back(bars[day].lnCloseA - (alpha + beta * bars[day].lnCloseB));
		kalman.S.push_back(0.0); //not used
		kalman.R.push_back(0.0);
	}
	
	std::vector<double> zMean;
	std::vector<double> zSd;
	std::vector<double> z = rollingZScore(kalman.spread, config.zWindow, &zMean, &zSd);
	std::vector<double> halfLife = rollingFrozenHalfLife(bars, kalman, config.gates.ouWindow);
	GateParams gateParams = config.gates;

	gateParams.minHalfLife = config.minHalfLife;
	gateParams.maxHalfLife = config.maxHalfLife;
	std::vector<GateDay> gates = computeGates(bars, kalman, gateParams);

	for (size_t index = 0; index < gates.size(); index++) { //only trade between the dates
		if (!config.tradeFrom.empty() && kalman.dates[index] < config.tradeFrom) {
			gates[index].canEnter = false;
			
		}
		if (!config.tradeUntil.empty() && kalman.dates[index] > config.tradeUntil) 
		{
			gates[index].canEnter = false;
		}
	}
	LegacyStatic result;
	
	result.trades = runTradingLoop(bars, kalman, z, zMean, zSd, halfLife, gates, config.trade, &result.daily);

	return result;
}

//runs a fixed hedge through both engines + checks they match
void checkStatic(const PairSpec& spec, const PairData& data, int trainFrom, int trainUntil, int tradeFrom, int tradeUntil, Tally& tally) {
	//1 ->works out a hedge from training days
	size_t trainStart = 0;
	size_t trainEnd = 0;
	while (trainStart < data.n && data.date[trainStart] < trainFrom) {
		trainStart += 1;
	}
	trainEnd = trainStart;
	
	while (trainEnd < data.n && data.date[trainEnd] <= trainUntil) 
	{
		trainEnd += 1;
	}
	
	if (trainEnd - trainStart < 300) { //not enough days to check
		return;
	}
	
	OlsFit ols = olsFit(data.lnA + trainStart, data.lnB + trainStart, trainEnd - trainStart);
	
	BacktestConfig config;
	config.tradeFrom = dateToString(tradeFrom);
	config.tradeUntil = dateToString(tradeUntil);

	//2-> gets an answer from the older code
	std::vector<Bar> barsA = loadCSV(spec.fileA);
	std::vector<Bar> barsB = loadCSV(spec.fileB);
	std::vector<AlignedBar> bars = alignBars(barsA, barsB);
	LegacyStatic reference = legacyStaticRun(bars, ols.alpha, ols.beta, config);

	

	//3-> gets an answer from the new engine (starts when trading does)
	PairEngine engine(legacyEngineConfig(config));
	bool started = false;
	for (size_t day = 0; day < data.n; day++)
	{
		if (!started && data.date[day] >= tradeFrom) {
			int signal = engine.addStaticSignal(ols.alpha, ols.beta, config.zWindow);
			engine.addRun(signal, legacyStrategyConfig(config));
			started = true;
		}
		engine.onBar(barAt(data, day));
		if (engine.candidateCount()) {
			engine.approveAll();
		}
	}
	engine.finish();
	compareRun(reference.trades, reference.daily, engine.trades, engine.dailyPnl, tally);
}

//checks that both of the loaders give the same prices
void checkPrices(const PairSpec& spec, const PairData& data, PairReport& report) {
	std::vector<Bar> barsA = loadCSV(spec.fileA);
	std::vector<Bar> barsB = loadCSV(spec.fileB);
	std::vector<AlignedBar> legacy = alignBars(barsA, barsB);
	report.pricesChecked = legacy.size();

	if (legacy.size() != data.n) {
		report.priceMismatches += 1;
	}
	
	for (size_t day = 0; day < legacy.size() && day < data.n; day++)
	{
		if (legacy[day].date != dateToString(data.date[day]) || !sameBits(legacy[day].closeA, data.closeA[day]) || !sameBits(legacy[day].closeB, data.closeB[day]) || !sameBits(legacy[day].lnCloseA, data.lnA[day]) ||
				!sameBits(legacy[day].lnCloseB, data.lnB[day])) {
			
			report.priceMismatches += 1;
		}
	}
	
}

//runs the same settings on both of engines
void checkRun(const PairSpec& spec, const PairData& data, const BacktestConfig& config, Tally& tally) {
	BacktestResult legacy = runBacktest(spec.fileA, spec.fileB, config);
	EngineRunResult engine = runPairEngine(data, config);
	compareRun(legacy.trades, legacy.dailyPnl, engine.trades, engine.dailyPnl, tally);
	
	
}

// checks quick test gives same answer as full 1
void checkGate(const PairData& data, PairReport& report) {
	BacktestConfig config{};
	PairEngine engine(legacyEngineConfig(config));
	(engine.gateForVerify()).checkEveryTest = true;
	int signal = engine.addKalmanSignal(config.kalman, config.zWindow);
	engine.addRun(signal, legacyStrategyConfig(config));
	for (size_t day = 0; day < data.n; day++) 
	{
		engine.onBar(barAt(data, day));
		
		if (engine.candidateCount()) {
			engine.approveAll();
		}
		
	}
	
	report.gateTests = (engine.gate()).tests;
	report.gateExact = engine.gate().exactTests;
	report.gateWorstGap = engine.gate().worstGap;
	report.gateMismatches = engine.gate().verdictMismatches;
}

//Cuts data short at 20 random places + checks nothing b4 moved
void checkTruncation(const PairSpec& spec, const PairData& data, PairReport& report) {
	if (data.n <= 900) { // too short
		return;
	}
	EngineRun fullClose = runEngineUpTo(data, data.n, FillModel::SameClose);
	EngineRun fullOpen = runEngineUpTo(data, data.n, FillModel::NextOpen);
	
	//each pair gets its own cuts from its name
	unsigned long long state = 1469598103934665603ULL;
	for (char thisCharacter : spec.label) { //turns name into a number
		state = (state ^ (unsigned char)thisCharacter) * 1099511628211ULL;
	}
	
	if (state == 0) { //Cant be 0
		state = 88172645463325252ULL;
	}
	
	for (int count = 0; count < 20; count++) { //20 random cuts
		size_t cut = 800 + (size_t)(nextRandom(state) % (data.n - 800)); //somewhere after day 800
		
		report.cuts += 1;
		report.cutMismatchesClose += truncationMismatches(data, fullClose, FillModel::SameClose, cut);
		report.cutMismatchesOpen += truncationMismatches(data, fullOpen, FillModel::NextOpen, cut);
	}
}

//does a walk forward on both of the engines
void checkWalkForward(const PairSpec& spec, const PairData& data, int firstTestYear, int lastTestYear, Tally& tally) {
	BacktestConfig base{};
	WalkForwardParams walkForward;
	
	
	//same settings every year
	walkForward.refit = false;
	walkForward.firstTestYear = firstTestYear;
	walkForward.lastTestYear = lastTestYear;
	WalkForwardResult legacy = runWalkForward(spec.fileA, spec.fileB, base, walkForward);
	EngineRun engine = engineWalkForward(data, base, walkForward);
	compareRun(legacy.oosTrades, legacy.oosDailyPnl, engine.trades, engine.daily, tally);
}

//does every check on a pair 
PairReport verifyPair(const PairSpec& spec, const PairData& data, bool all, int firstTestYear, int lastTestYear) {
	PairReport report;
	report.bars = data.n;
	

	//1-> are prices the same
	checkPrices(spec, data, report);

	//2-> a normal run
	checkRun(spec, data, BacktestConfig{}, report.single);
	
	
	//3-> does quick test give the same answer
	checkGate(data, report);
	
	//4 ->checks that it can't see future
	checkTruncation(spec, data,report);
	
	if (!all) { //rest only if asked for
		return report;
	}
	
	//5-> a walk forward
	checkWalkForward(spec, data, firstTestYear, lastTestYear, report.walkForward);
	
	
	//6 -> a fixed hedge for 2 different years
	for (int thisYear : {firstTestYear, lastTestYear - 1}) 
	{
		checkStatic(spec, data, (thisYear - 3) * 10000 + 101, (thisYear - 1) * 10000 + 1231, thisYear * 10000 + 101, thisYear * 10000 + 1231, report.staticRun);
	}
	
	//7  -> a run for each of the other settings
	for (const BacktestConfig& config : variantConfigs()) 
	{
		checkRun(spec, data, config, report.variants);

	}
	return report;
}

//prints result of a check on a single line
void printTally(const char* name, const Tally& tally) {
	if (tally.runs == 0) //wasn't run
	{
		return;
	}
	
	std::cout << "  " << std::left << std::setw(20) << name << std::right << tally.runsIdentical << "/" << tally.runs;
	std::cout << " runs match (" << tally.runsBitIdentical << " bit for bit), " << tally.trades;
	std::cout << " trades, largest difference: trade field " << std::scientific << std::setprecision(1);
	std::cout << tally.maxTradeDiff << ", daily P&L " << tally.maxDailyDiff << std::defaultfloat;
	std::cout << std::setprecision(6); //put number format back to normal
	if (!tally.clean()) {
		std::cout << "   <-- MISMATCH: " << tally.tradeCountMismatches << " trade counts, " << tally.fieldMismatches;
		std::cout << " trade fields, " << tally.dailyMismatches << " daily values";
	} 

	std::cout << "\n";
	

}

//totals of every pair added together
struct VerifyTotals
{
	Tally single;
	Tally variants;
	Tally walkForward;
	Tally staticRun;
	size_t gateTests = 0;
	size_t gateExact = 0;
	size_t gateMismatches = 0;
	size_t cuts = 0;
	size_t cutMismatchesClose = 0;
	size_t cutMismatchesOpen = 0;
	size_t bars = 0;
	size_t failed = 0;
	size_t pricesChecked = 0;
	size_t priceMismatches = 0;
	double gateWorstGap = 0;
};

//prints any pair that had an error
void printThrown(const std::vector<PairSpec>& specs, const std::vector<PairReport>& reports) {
	for (size_t count = 0; count < reports.size(); count++)  //every pair that had an error
	{
		if (!reports[count].error.empty()) {
			std::cout << "  " << specs[count].label << " threw: " << reports[count].error << "\n";
		}
	}
}

//adds up results of all pairs
VerifyTotals sumReports(const std::vector<PairReport>& reports) {
	VerifyTotals total;
	
	for (size_t count = 0; count < reports.size(); count++)
	{
		const PairReport& report = reports[count];
		if (!report.error.empty()) {
			total.failed += 1;
		} else {
			
			total.single.add(report.single);
			total.variants.add(report.variants);
			total.walkForward.add(report.walkForward);
			total.staticRun.add(report.staticRun);
			total.gateTests += report.gateTests;
			
			total.gateExact += report.gateExact;
			total.gateMismatches += report.gateMismatches;
			
			//worst 1 not a total
			total.gateWorstGap = std::max(total.gateWorstGap, report.gateWorstGap);
			total.cuts += report.cuts;
			total.cutMismatchesClose += report.cutMismatchesClose;
			total.cutMismatchesOpen += report.cutMismatchesOpen;
			
			total.bars += report.bars;
			total.pricesChecked += report.pricesChecked;
			total.priceMismatches += report.priceMismatches;
		}
	} 
	
	return total;
}

//Prints a report of the results
void printVerify(const std::string& listFile, size_t pairs, const VerifyTotals& total) {
	std::cout << "verify: " << pairs << " pairs, " << total.bars << " pair-bars (" << listFile << ")\n";
	
	std::cout << "prices: " << total.pricesChecked << " aligned bars from the new loader against the legacy loader, ";
	std::cout << total.priceMismatches << " differ (date, close and log close compared bit for bit)\n";
	std::cout << "legacy pipeline vs event engine, same-close fills (tolerance 1e-9):\n";
	printTally("single run", total.single);
	printTally("other settings", total.variants);
	printTally("walk-forward", total.walkForward);
	printTally("static hedge", total.staticRun);
	std::cout << "johansen gate: " << total.gateTests << " tests, " << total.gateExact;
	std::cout << " fell back to the exact test, " << total.gateMismatches;
	std::cout << " verdicts differed from the exact test, largest quick-vs-exact trace gap " << std::scientific;
	std::cout << std::setprecision(1) << total.gateWorstGap << std::defaultfloat << std::setprecision(6);
	std::cout << " of the critical value (the fallback margin is 1e-05)\n";
	std::cout << "truncation: " << total.cuts;
	std::cout << " cuts per fill model, values changed before the cut: " << total.cutMismatchesClose;
	std::cout << " (same-close), " << total.cutMismatchesOpen << " (next-open)\n";
}
}

//checks every pair in the list
int runVerify(const std::string& listFile, bool all, unsigned threads, int firstTestYear, int lastTestYear) {
	std::vector<PairSpec> specs = readPairList(listFile);
	Market market;
	market.load(specs, 0, threads);
	
	std::vector<PairReport> reports(specs.size());
	parallelFor(specs.size(), threads, [&](size_t k) {
		
		
		//each pair only writes to its own slot -> threads cant clash
		try
		{
			PairData data;
			
			alignPair(market.series(specs[k].fileA), market.series(specs[k].fileB), data);
			reports[k] = verifyPair(specs[k], data, all, firstTestYear, lastTestYear);
		}
		catch (const std::exception& error) { //1 bad pair can't stop rest
			reports[k].error = error.what();
		}
	});

	printThrown(specs, reports);
	VerifyTotals total = sumReports(reports);
	printVerify(listFile, specs.size(), total);
	
	bool pass = total.failed == 0 && total.single.clean() && total.variants.clean() && total.walkForward.clean() && total.staticRun.clean() && total.gateMismatches == 0 &&
			total.cutMismatchesClose == 0 && total.cutMismatchesOpen == 0 && total.priceMismatches == 0;
	if (pass) 
	{ 
		std::cout << "RESULT: PASS\n";
		return 0;
	}
	std::cout << "RESULT: FAIL\n";
	return 1;
}

