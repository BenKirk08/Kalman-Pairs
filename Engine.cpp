#include "Engine.h"
#include "Matrix.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
	
/**
 * Small functions
 */

//Turns reason a trade closed into text-> used in reports
const char* exitReasonName(ExitReason reason) {
	switch (reason) {
		case ExitReason::Target:
			return "target";
		case ExitReason::Stop:
			return "stop";
		
		case ExitReason::Timeout:
			return "timeout";
		
		case ExitReason::End:
			return "end";
		default:
			return ""; //None
	}
	
} 

//turns a trade into the older type-> this has its dates as text
PairTrade toPairTrade(const EngineTrade& trade) {
	PairTrade pairTrade{};
	pairTrade.entryDate = dateToString(trade.entryDate);
	pairTrade.exitDate = dateToString(trade.exitDate);
	pairTrade.direction = trade.direction;
	pairTrade.zEntry = trade.zEntry;
	pairTrade.zExit = trade.zExit;
	pairTrade.pnl = trade.pnl;
	pairTrade.entryNotional = trade.entryNotional;

	pairTrade.holdingDays = trade.holdingDays;
	pairTrade.exitReason = exitReasonName(trade.reason);
	pairTrade.cost = trade.cost;
	pairTrade.netPnl = trade.netPnl;
	return pairTrade;
	
}

//rounds a number up to 1, 2, 4, 8 etc
static size_t powerOfTwoAtLeast(size_t minimum) {
	size_t power = 1;

	while (power < minimum) { //doubles until its big enough
		power *= 2;
	}
	
	return power;
}

//makes space for past prices + empties it
void BarRing::init(size_t capacity) {
	size_t slots = powerOfTwoAtLeast(capacity);
	ringLnA.assign(slots, 0.0);
	ringLnB.assign(slots, 0.0);
	ringDate.assign(slots, 0);
	mask = slots - 1;
	count = 0;
}



/**
 * Signals
 */

//how close quick z can be b4 exact 1's used instead
static constexpr double Z_MARGIN = 1e-4;
static constexpr double Z_MIN_VAR_SHARE = 1e-6; // quick z isn't used if there's nearly no movement

//how often totals get worked out again -> stops small errors building up
static constexpr size_t Z_REFRESH_EVERY = 256;
static constexpr size_t OLS_REBUILD_EVERY = 512;
static constexpr double Z_LEAVER_LIMIT = 1e4; //totals are also redone if value that left was massive

//Clears everything in this signal + turns it on
void SignalEngine::resetHistory(size_t zWindow, size_t historyWindow) {
	zLookback = zWindow;
	invZLookback = 1.0 / (double)zLookback;
	fixedZ = false;
	
	
	//1 extra as commit reads value thats just left
	spreadHistory.assign(powerOfTwoAtLeast(std::max(zWindow, historyWindow) + 1), 0.0);
	historyMask = spreadHistory.size() - 1;
	count = 0;
	centre = 0;
	sum = 0;
	sumSq = 0;
	sinceRefresh = 0;
	fastOk = false;
	live = true;
}


//starts a Kalman signal ->its hedge changes every day
void SignalEngine::startKalman(const KalmanParams& params, size_t zWindow, size_t historyWindow) {
	kind = Kind::Kalman;
	kalmanParams = params; //filter's made on the 1st day
	resetHistory(zWindow, historyWindow);
}

//starts a rolling OLS signal -> hedge comes from a window of past days 
void SignalEngine::startRollingOls(size_t window, size_t zWindow, size_t historyWindow) {
	kind = Kind::RollingOls;
	olsWindow = window;
	olsCount = 0;
	olsSinceRebuild = 0;
	centreX = 0;
	centreY = 0;
	sumX = 0;
	sumY = 0;
	sumXX = 0;
	sumXY = 0;
	resetHistory(zWindow, historyWindow);
}
	
//starts a signal off w/the 1st day's prices
void SignalEngine::seed(double lnA0, double lnB0) {
	if (kind == Kind::Kalman) {
		filter = initialiseKalman(lnA0, lnB0, kalmanParams);
	}
	else if (kind == Kind::RollingOls) {
		centreX = lnB0;
		
		//1st day counts as 0,0
		centreY = lnA0;
		olsCount = 1;
	}
}

//starts a static signal-> its hedge never changes
void SignalEngine::startStatic(double alpha, double beta, const BarRing& bars, size_t zWindow, size_t historyWindow, double trainingSd) {
	kind = Kind::Static;
	staticAlpha = alpha;
	staticBeta = beta;
	resetHistory(zWindow,historyWindow);
	fixedZ = trainingSd > 0.0;  //0 ->  normal z
	fixedSd = trainingSd;
	size_t keep = std::max(zWindow, historyWindow);
	
	//Works out spreads for days already seen so there's no wait
	size_t barCount = bars.size();
	
	//no. of past days that can be used (1st day has no spread)
	size_t available = 0;
	
	if (barCount > 0) {
		available = std::min(barCount - 1, bars.capacity() - 1);
	}
	
	size_t take = std::min(keep, available);
	
	for (size_t bar = barCount - take; bar < barCount; bar++) { //oldest 1st
		spreadHistory[count & historyMask] = bars.lnA(bar) - (staticAlpha + staticBeta * bars.lnB(bar));
		count += 1;
	}
	refreshSums();
}

//adds up all of the totals again from scratch
void SignalEngine::refreshSums() {
	sinceRefresh = 0;
	size_t from = 0;
	if (count > zLookback) { //not enough yet -> use all
		from = count - zLookback;
	}
	if (count) { //keep numbers small
		centre = past(count - 1);
	}
	else 
	{
		centre = 0.0;
	}
	sum = 0;
	sumSq = 0;
	
	for (size_t position = from; position < count; position++) {
		double x = past(position) - centre;
		sum += x;

		sumSq += x * x;
	}
}

//adds up all of OLS totals again from scratch
void SignalEngine::rebuildOls(const BarRing& bars) {
	olsSinceRebuild = 0;
	size_t barCount = bars.size();
	centreX = bars.lnB(barCount - 1);
	centreY = bars.lnA(barCount - 1);
	sumX = 0;
	sumY = 0;
	sumXX = 0;
	sumXY = 0;
	
	for (size_t bar = barCount - olsCount; bar < barCount; bar++) { //Every day in a window
		double x = bars.lnB(bar) - centreX;
		double y = bars.lnA(bar) - centreY;
		sumX += x;
		sumY += y;
		sumXX += x * x;
		sumXY += x * y;
		
	}
	
}

//works out today's spread + if quick z can be used
void SignalEngine::onBar(double lnA, double lnB) {
	if (kind == Kind::Static)
	{
		alphaPrior = staticAlpha;
		betaPrior = staticBeta;
		spread = lnA - (staticAlpha + staticBeta * lnB);
	}
	else if (kind == Kind::Kalman) { //saves what filter thought w/out seeing today's price
		alphaPrior = filter.x[0];
		betaPrior = filter.x[1];
		
		spread = kalmanStep(filter, lnA, lnB).innovation;
	}
	else { //fits an OLS line to the days up to yesterday
		double n = (double)olsCount;
		double denominator = n * sumXX - sumX * sumX;
		
		if (olsCount >= 2 && denominator > 0.0) { //needs 2 points to draw a line
			betaPrior = (n * sumXY - sumX * sumY) / denominator; //slope 
			alphaPrior = centreY + (sumY - betaPrior * sumX) / n - betaPrior * centreX; // intercept
		}
		else { // can't fit -> use 1 
			betaPrior = 1.0;
			alphaPrior = centreY - centreX;
		}
		spread = lnA - (alphaPrior + betaPrior * lnB);
	}
	
	if (fixedZ) {
		
		// fixed sd so always works
		fastOk = true;

		return;
	}

	if (count >= zLookback) { //quick z -> not accurate if there's nearly no movement
		double mean = sum * invZLookback;
		double meanSq = sumSq * invZLookback;
		
		fastVariance = meanSq - mean * mean;
		fastOk = fastVariance > Z_MIN_VAR_SHARE * meanSq;
		fastDeviation = (spread - centre) - mean;
	}
	else { //not enough days yet
		fastOk = false;
	}
}

//quick check ->exact z isn't needed most days
bool SignalEngine::absZCertainlyBelow(double limit) const {
	double safeLimit = limit * (1.0 - Z_MARGIN); //slightly under so close ones get checked properly
	
	if (fixedZ) { //no division needed
		return (std::abs(spread) < safeLimit * fixedSd);
	}

	if (!fastOk) {
		return false;
	}

	//compares squares of both as a square root's slow
	return fastDeviation * fastDeviation < safeLimit * safeLimit * fastVariance;
}

//works out exact z-> same as the older version's
ZScore SignalEngine::zExact() const {
	ZScore out;
	if (fixedZ) {
		out.mean = 0.0;
		out.sd = fixedSd;
		out.z = (spread - out.mean) / out.sd;
		return out;
	}
	//DON'T change these 2 loops -> last digit depends on how they're compiled
	size_t window = zLookback;
	size_t first = count - window; //today's isn't in yet
	double mean = 0;
	for (size_t index = 0; index < window; index++) {
		mean += past(first + index);
	} 
	mean /= (double)window;

	double variance = 0;
	for (size_t index = 0; index < window; index++) 
	{
		variance += ((past(first + index) - mean) * (past(first + index) - mean));
	}
	
	variance /= (double)window; //n not n - 1
	double sd = std::sqrt(variance);

	//0/0 gives NaN-> counts as no z
	out.z = (spread - mean) / sd;
	
	out.mean = mean;
	out.sd = sd;
	
	return out;
}


// half-life of a spread over the last so many days -> used by a gate
OUResult SignalEngine::gateOU(size_t window, std::vector<double>& scratch) const 
{
	if (count < window) { // Not enough days yet
		OUResult none{};
		none.meanReverting = false;
		none.halfLife = -1.0; //same as fitOU gives
		return none;
	}
	
	scratch.resize(window);
	for (size_t position = 0; position < window; position++) { //Oldest 1st
		scratch[position] = past(count - window + position);
	}
	return fitOU(scratch, 0, window);
}

//adds today's spread to history
void SignalEngine::commit(const BarRing& bars) {
	if (kind == Kind::RollingOls) 
	{
		//adds today to the totals + takes oldest day away
		size_t t = bars.size() - 1;
		double x = bars.lnB(t) - centreX;
		double y = bars.lnA(t) - centreY;
		sumX += x;
		sumY += y;
		sumXX += x * x;
		
		sumXY += x * y;
		olsCount += 1;
		if (olsCount > olsWindow) { //too many-> drop oldest
			double xLeaving = bars.lnB(t - olsWindow) - centreX;
			double yLeaving = bars.lnA(t - olsWindow) - centreY;
			sumX -= xLeaving;
			sumY -= yLeaving;
			sumXX -= xLeaving * xLeaving;
			sumXY -= xLeaving * yLeaving;
			olsCount = olsWindow;
		}
		
		olsSinceRebuild += 1;
		
		if (olsSinceRebuild >= OLS_REBUILD_EVERY) {
			rebuildOls(bars);
		}
	} 
	
	spreadHistory[count & historyMask] = spread;
	count += 1;
	
	if (fixedZ) { //totals aren't needed
		return;
	}
	
	double x = spread - centre;
	sum += x;
	sumSq += x * x;
	if (count > zLookback)
	{
		double leaving = past(count -1 - zLookback) - centre; //just left window
		sum -= leaving;
		sumSq -= leaving * leaving;
		
		
		//written w/a ! -> this means NaN gets counted too
		sinceRefresh += 1;
		
		if (sinceRefresh >= Z_REFRESH_EVERY || !(leaving * leaving < Z_LEAVER_LIMIT * sumSq))
		{
			refreshSums();
		}
		
	}
	
}

/**
 * Cointegration gate
 */



static constexpr double JOHANSEN_MARGIN = 1e-5; //how close quick test can be b4 full 1's used
static constexpr size_t JOHANSEN_REBUILD_EVERY = 2048;
static constexpr double MIN_DET_SHARE = 1e-3; //matrix must be easy enough to invert
static constexpr double MIN_DET = 1e-11;


//sets every  total to 0
void RollingJohansen::zeroSums() {
	for (int count = 0; count < 2; count++) {
		sumD[count] = 0;
		sumY[count] = 0;
		
	}
	
	for (int count = 0; count < 3; count++)
	{
		sumDD[count] = 0;
		sumYY[count] = 0;
	}
	for (int count = 0; count < 4; count++) {
		sumDY[count] = 0;
	}
	
}


//sets up the test + clears anything left from b4
void RollingJohansen::start(const GateParams& params) {
	window = params.johansenWindow;
	recomputeEvery = params.recomputeEvery;
	warmUp = std::max(params.johansenWindow, params.ouWindow); //both windows need to be full
	closeAfter = params.closeAfter;
	openAfter = params.openAfter;

	gateOpen = false; //starts  closed
	failStreak = 0;
	passStreak = 0;
	centreA = 0;
	centreB = 0;
	zeroSums();

	sinceRebuild = 0;
	tests = 0;
	exactTests = 0;
	worstGap = 0;
	verdictMismatches = 0;
	scratchA.resize(window);
	scratchB.resize(window);
	
	//work out limits now so there's no log later
	double T = (double)(window - 1); // 1 less as 1st day has no change
	
	productPass = std::exp(-johansenLargestCritical() * (1.0 + JOHANSEN_MARGIN) / T);
	productFail = std::exp(-johansenSmallestCritical() * (1.0 - JOHANSEN_MARGIN) / T);
}

//adds 1 day to totals (or takes it away)
void RollingJohansen::addRow(const BarRing& bars, size_t row, double sign) 
{
	double changeA = bars.lnA(row) - bars.lnA(row - 1);
	double changeB = bars.lnB(row) - bars.lnB(row - 1);
	double levelA = bars.lnA(row - 1) - centreA;
	double levelB = bars.lnB(row - 1) - centreB;
	sumD[0] += sign * changeA;
	sumD[1] += sign * changeB;
	sumY[0] += sign * levelA;
	sumY[1] += sign * levelB;
	sumDD[0] += sign * (changeA * changeA);
	
	// A w/A, A w/B, B w/B
	sumDD[1] += sign * (changeA * changeB);
	sumDD[2] += sign * (changeB * changeB);
	sumYY[0] += sign * (levelA * levelA);
	sumYY[1] += sign * (levelA * levelB);
	sumYY[2] += sign * (levelB * levelB);
	sumDY[0] += sign * (changeA * levelA);
	sumDY[1] += sign * (changeA * levelB); //Change x level
	sumDY[2] += sign * (changeB * levelA);
	sumDY[3] += sign * (changeB * levelB);
}

//Adds up every row in a window again-> stops small errors building up
void RollingJohansen::rebuild(const BarRing& bars, size_t t) {
	sinceRebuild = 0;
	centreA = bars.lnA(t);
	centreB = bars.lnB(t);
	zeroSums();
	for (size_t row = t + 2 - window; row <= t; row++) { //adds up whole window again
		addRow(bars, row, 1.0);
	}
}

//adds today to the totals + does a test if its due
bool RollingJohansen::onBar(const BarRing& bars, size_t t) {
	if (t == 1) { //measure from 1st day
		centreA = bars.lnA(0);
		centreB = bars.lnB(0);
	}
	addRow(bars, t, 1.0);
	if (t >= window) { //Take oldest away
		addRow(bars, t + 1 - window, -1.0);
	}
	sinceRebuild += 1;
	if (sinceRebuild >= JOHANSEN_REBUILD_EVERY && t >= window) {
		rebuild(bars, t);

	}
	
	size_t spreadIndex = t - 1; //1st day has no spread so 1 behind
	
	if (spreadIndex >= warmUp && (spreadIndex - warmUp) % recomputeEvery == 0) {  // only tests every few days
		bool pass = test(bars, t);
		if (pass) {
			passStreak += 1;
			failStreak = 0;
		}
		else {
			failStreak += 1;
			passStreak = 0;
		}

		//needs a few in a row -> it doesn't keep flipping
		if (gateOpen && failStreak >= closeAfter) {
			gateOpen = false;
		}
		
		if (!gateOpen && passStreak >= openAfter) {
			gateOpen = true;
		}
	}
	
	return gateOpen;
}


//does a full test on the last 750 days
JohansenResult RollingJohansen::exactTest(const BarRing& bars, size_t t) {
	for (size_t count = 0; count < window; count++) {
		scratchA[count] = bars.lnA(t + 1 - window + count);
		scratchB[count] = bars.lnB(t + 1 - window + count);
	}
	return johansenExact(scratchA.data(), scratchB.data(), window);
}

//Gets the 4 matrices from totals-> doesn't go over every day again
MomentMatrices RollingJohansen::momentsFromSums(double n, double meanDA, double meanDB) const 
{
	double meanYA = sumY[0] / n;
	double meanYB = sumY[1] / n;
	MomentMatrices S;
	
	S.S00[0][0] = sumDD[0] / n - meanDA * meanDA; // changes
	S.S00[0][1] = sumDD[1] / n - meanDA * meanDB;
	S.S00[1][0] = S.S00[0][1];
	S.S00[1][1] = sumDD[2] / n - meanDB * meanDB;
	S.S11[0][0] = sumYY[0] / n - meanYA * meanYA; //levels
	S.S11[0][1] = sumYY[1] / n - meanYA * meanYB;
	S.S11[1][0] = S.S11[0][1];
	S.S11[1][1] = sumYY[2] / n - meanYB * meanYB;
	S.S01[0][0] = sumDY[0] / n - meanDA * meanYA; //changes w/levels
	S.S01[0][1] = sumDY[1] / n - meanDA * meanYB;
	S.S01[1][0] = sumDY[2] / n - meanDB * meanYA; 
	S.S01[1][1] = sumDY[3] / n - meanDB * meanYB;
	S.S10 = transpose(S.S01);
	return S;
}

//checks quick test can be trusted-> near identical shares cause errors
static bool wellConditioned(const MomentMatrices& S, double det00, double det11) {
	return det00 > MIN_DET_SHARE * S.S00[0][0] * S.S00[1][1] && det11 > MIN_DET_SHARE * S.S11[0][0] * S.S11[1][1] && det00 >= MIN_DET && det11 >= MIN_DET;
}


//gets whats needed w/out finding eigenvalues-> much quicker
static double oneMinusEigenProduct(const MomentMatrices& S, double det00, double det11) {
	double u00 = S.S00[0][0]; //u = changes, v = levels, s = both 
	double u01 = S.S00[0][1];
	double u11 = S.S00[1][1];
	double v00 = S.S11[0][0];
	double v01 = S.S11[0][1];
	double v11 = S.S11[1][1];
	double s00 = S.S01[0][0];
	double s01 = S.S01[0][1];
	double s10 = S.S01[1][0];
	double s11 = S.S01[1][1];
	double m00 = u11 * s00 - u01 * s10;
	double m01 = u11 * s01 - u01 * s11;
	double m10 = u00 * s10 - u01 * s00;
	double m11 = u00 * s11 - u01 * s01;
	double n00 = v11 * s00 - v01 * s01;
	double n01 = v11 * s10 - v01 * s11;
	double n10 = v00 * s01 - v01 * s00;
	double n11 = v00 * s11 - v01 * s10;
	double scale = 1.0 / (det00 * det11);
	double traceK = (n00 * m00 + n01 * m10 + n10 * m01 + n11 * m11) * scale;
	double det01 = s00 * s11 - s01 * s10;
	double product = 1.0 - traceK + det01 * det01 * scale;
	return product;
}


//true-> quick test was enough + verdict has the answer
bool RollingJohansen::quickVerdict(const MomentMatrices& S, double product, double meanDA, double meanDB, double n, bool& verdict) const {
	bool decided = false;
	
	if (product < productPass) //definitely passes
	{
		
		decided = true;
		verdict = true;
	}
	else if (product > productFail) { //definitely fails
		decided = true;
		verdict = false;
	}
	else {
		//in the middle-> need the exact critical value
		JohansenResult result = johansenFromMoments(S, {meanDA, meanDB}, n);
		if (std::abs(result.trace0 - result.criticalValue) > JOHANSEN_MARGIN * result.criticalValue) 
		{
			//not too close-> its ok
			decided = true;
			verdict = result.isCointegrated;
		}
	}
	return decided;
} 
	
//only used by verify -> compares an answer w/full test's
void RollingJohansen::compareWithExact(const BarRing& bars, size_t t, double n,double product, bool verdict) {
	JohansenResult exact = exactTest(bars, t);
	double gap = std::abs(-n * std::log(product) - exact.trace0) / exact.criticalValue;
	if (gap > worstGap) 
	{
		worstGap = gap;
	}
	if (exact.isCointegrated != verdict) {
		verdictMismatches += 1;
	}
	
}

//asks full test if a pair moves together
bool RollingJohansen::exactVerdict(const BarRing& bars, size_t t) {
	try {
		JohansenResult result = exactTest(bars, t);
		return result.isCointegrated;
	}
	catch (const std::runtime_error&) {
		//prices nearly identical so cant be tested ->counts as a fail
		return false;
	}
}

//True if this pair moves together -> quick test 1st then full
bool RollingJohansen::test(const BarRing& bars, size_t t) {
	tests += 1;
	
	double n = (double)(window - 1);
	double meanDA = sumD[0] / n;
	double meanDB = sumD[1] / n; //average daily change
	MomentMatrices S = momentsFromSums(n, meanDA, meanDB);
	
	//tries the quick test 1st as its enough most of the time
	double det00 = determinant(S.S00);
	double det11 = determinant(S.S11);
	if (wellConditioned(S, det00, det11)) {
		double product = oneMinusEigenProduct(S, det00, det11);
		bool verdict = false;
		
		if (quickVerdict(S, product, meanDA, meanDB, n, verdict)) {
			if (checkEveryTest) 
			{
				compareWithExact(bars, t, n, product, verdict);
			}
			return verdict;
		}
	}
	
	exactTests += 1;
	return exactVerdict(bars, t);
}



/**
 * Engine
 */

//sets up an engine for a pair-> strategies get added after
PairEngine::PairEngine(const EngineConfig& engineConfig) : config(engineConfig) {
	size_t needed = std::max(config.gates.johansenWindow, config.gates.ouWindow) + 2; //Keeps enough days for longest window thats used
	
	bars.init(std::max(config.historyBars, needed));
	johansen.start(config.gates);
	historyWindow = config.gates.ouWindow;
	
}

//Adds a Kalman signal + returns its id
int PairEngine::addKalmanSignal(const KalmanParams& params, size_t zWindow) 
{
	if (bars.size() != 0) 
	{
		throw std::runtime_error("the kalman signal has to be added before the first bar");
	}
	signals.emplace_back();
	(signals.back()).startKalman(params, zWindow, historyWindow);
	
	
	//index is used  as its id
	return ((int)signals.size() - 1);
}

//same but for a rolling OLS signal 
int PairEngine::addRollingOlsSignal(size_t olsWindow, size_t zWindow) {
	if (bars.size() != 0) {
		throw std::runtime_error("the rolling OLS signal has to be added before the first bar");
	}
	
	if (olsWindow + 2 > bars.capacity()) { //Not enough days kept
		throw std::runtime_error("rolling OLS window is longer than the price history kept");
	}
	
	signals.emplace_back();
	
	signals.back().startRollingOls(olsWindow, zWindow, historyWindow);
	return ((int)signals.size() - 1);
}

int PairEngine::addStaticSignal(double alpha, double beta, size_t zWindow, double fixedSd) { // same again but this hedge never changes
	signals.emplace_back();
	(signals.back()).startStatic(alpha, beta, bars, zWindow, historyWindow, fixedSd);
	return ((int)signals.size() -1);
}

// Id stays the same -> any strategy that uses it can carry on
void PairEngine::restartStaticSignal(int signal, double alpha, double beta, size_t zWindow, double fixedSd) {
	signals[(size_t)signal].startStatic(alpha, beta, bars, zWindow, historyWindow, fixedSd);
}

//turns a signal off -> saves working it out for nothing
void PairEngine::stopSignal(int signal) {
	signals[(size_t)signal].live = false;
}


//Adds a strategy that trades on this signal
int PairEngine::addRun(int signal, const StrategyConfig& strategyConfig) {
	Run run;
	run.signal = signal;
	run.config = strategyConfig;
	runs.push_back(run);
	activeRuns.push_back((int)runs.size() - 1);
	
	return ((int)runs.size() - 1);
}

//turns a strategy on / off
void PairEngine::setRunEnabled(int runIndex, bool enabled) {
	runs[(size_t)runIndex].enabled = enabled;
}

//Makes a strategy use this hedge instead of the signal's
void PairEngine::setRunLegBeta(int runIndex, bool use, double beta) {
	runs[(size_t)runIndex].useLegBeta = use;
	runs[(size_t)runIndex].legBeta = beta;
	
}

//lets a strategy trade again w/o waiting for z to calm down
void PairEngine::clearCoolOff(int runIndex) {
	runs[(size_t)runIndex].coolOff = false;
}
	
//cancels an order that's waiting-> true if there was 1
bool PairEngine::cancelPendingEntry(int runIndex) 
{
	Run& run = runs[(size_t)runIndex];
	if (run.pending != Pending::EntryApproved && run.pending != Pending::AwaitingRisk) //Can only be cancelled if it hasnt gone through yet
	{
		return false;
	}
	
	run.pending = Pending::None;
	return true;
}


//forgets about a trade-> nothing gets saved
void PairEngine::flattenRun(int runIndex) {
	Run& run = runs[(size_t)runIndex];
	run.state = 0; //no trade gets saved
	run.pending = Pending::None;
	run.coolOff = false;
	run.markFromFill = false;
}


//Keeps going until there isn't an event left
void PairEngine::drain() {
	Event event;
	
	while (queue.pop(event)) 
	{
		switch (event.type) {
			case EventType::Bar:
				onBarEvent(event.bar);
				break;
			case EventType::Order: //wants to buy / sell
				onOrderEvent(event);
				break;
			
			case EventType::Fill:
				onFillEvent(event);
				break;
		}
	}

}

//does everything that happens in a day
void PairEngine::processBar() 
{ 
	size_t t = bars.size();
	
	for (int thisRunIndex : candidates) { //never got an answer -> counts as a no
		Run& run = runs[(size_t)thisRunIndex];
		if (run.pending == Pending::AwaitingRisk) {
			run.pending = Pending::None;
		}
	}

	candidates.clear();
	
	fills.clear();
	
	if (marksDirty) {  //Set profits back to 0
		for (int thisRunIndex : activeRuns) { //Every strategy thats still going
			runs[(size_t)thisRunIndex].markToday = 0.0;
		}
		
		marksDirty = false;
	}
	
	if (t == 0) { // 1st day only sets things up
		startFirstBar(today);
		return;
	}
	bars.push(today.lnA - rebaseOffsetA, today.lnB - rebaseOffsetB, today.date);
	if (config.keepDaily) 
	{
		dailyPnl.push_back(0.0);
	}

	dailyTouched = false;
	
	if (config.fill == FillModel::NextOpen) {  //morning-> an order from yesterday goes through
		
		fillPendingAtOpen(today, t);
	}
	
	//evening-> each strategy decides what to do
	pushEvent(EventType::Bar, 0, t);
	drain();
}


//sets everything up on the 1st day -> no trades yet
void PairEngine::startFirstBar(const BarData& bar) {
	if (config.rebase > 0.0) {
		//makes both prices start the same
		rebaseOffsetA = bar.lnA - std::log(config.rebase);
		rebaseOffsetB = bar.lnB - std::log(config.rebase);
	}
	bars.push(bar.lnA - rebaseOffsetA, bar.lnB - rebaseOffsetB, bar.date);
	
	for (SignalEngine& signalEngine : signals) { //each signal
		signalEngine.seed(bar.lnA - rebaseOffsetA, bar.lnB - rebaseOffsetB);
	}
}

//Every order from yesterday goes through at today's open price
void PairEngine::fillPendingAtOpen(const BarData& bar, size_t t) {
	bool openOk = (bar.openA == bar.openA) && (bar.openB == bar.openB); //NaN isn't equal to itself so this checks for it
	
	for (int thisRunIndex : activeRuns) 
	{
		Run& run = runs[(size_t)thisRunIndex];
		if (!(run.pending != Pending::EntryApproved && run.pending != Pending::Exit)) { 
			run.ticket.fillBar = t;
			
			
			// If an open's missing-> uses close of both instead
			if (openOk) { 
				run.ticket.fillPriceA = bar.openA;
				run.ticket.fillPriceB = bar.openB;
				
			}
			else 
			{
				run.ticket.fillPriceA = bar.closeA;
				run.ticket.fillPriceB = bar.closeB;
				closeFallbackFills += 1;
				
			}

			run.pending = Pending::None;
			pushEvent(EventType::Fill, thisRunIndex, t);
		}
	}
	//b4 the  strategies look
	drain();
}

// adds a event to the end of the queue
void PairEngine::pushEvent(EventType type, int runIndex, size_t bar) {
	
	Event event;
	event.type = type;
	
	event.run = runIndex;
	event.bar = bar;
	queue.push(event);
}

//called when theres no more days left
void PairEngine::finish() {
	if (!config.forceCloseAtEnd || bars.size() == 0) {
		return;
	}
	// Closes any trade thats still open on the last day
	size_t lastBar = bars.size() - 1;
	for (size_t count = 0; count < runs.size(); count++) { //Each strategy
		Run& run = runs[count];
		if (run.state != 0)
		{
			queueCloseOrder(run, (int)count, lastBar, ExitReason::End);
		}
	}
	drain();

}

//profit from both sides of a trade added together
static double legsPnl(int state, double sharesA, double moveA, double sharesB, double moveB) {
	return state * (sharesA * moveA - sharesB * moveB);
	
}


//adds some profit on to a strategy's total for day
void PairEngine::book(Run& run, size_t bar, double amount) {
	run.markToday += amount;
	marksDirty = true;
	
	if (!config.keepDaily) {
		return;
	}
	// 1st of the day replaces instead of adding so last digit stays the same
	if (!dailyTouched) {
		//1st day has no profit so 1 behind
		dailyPnl[bar - 1] = amount;
		dailyTouched = true;
	}
	else { //Already has some profit today
		dailyPnl[bar - 1] += amount;
	}
}


//everything that happens on a new day -> order of these matters
void PairEngine::onBarEvent(size_t bar) {
	//1 -> updates gate + each of the signals
	johansenOK = johansen.onBar(bars, bar);
	double lnA = bars.lnA(bar);
	double lnB = bars.lnB(bar);
	
	for (SignalEngine& thisSignalEngine : signals) { // each signal thats on
		if (thisSignalEngine.live) {
			thisSignalEngine.onBar(lnA, lnB);
		} 
	}
	
	//2-> each strategy decides if it should buy / sell
	bool anyFinished = false;
	
	for (size_t count = 0; count < activeRuns.size(); count++) {
		strategyOnBar(activeRuns[count], bar);
		
		if (!runs[(size_t)activeRuns[count]].active) 
		{
			anyFinished = true;
		}
	}
	
	if (traceOut && tracedSignal >= 0 && signals[(size_t)tracedSignal].live) {
		recordTraceRow(bar, lnA, lnB);
	}
	

	//3->save today's spread (must be after so nothing uses it early)
	for (SignalEngine& thisSignalEngine : signals) 
	{
		if (thisSignalEngine.live)
		{
			thisSignalEngine.commit(bars);
		}
	}
	
	if (anyFinished) {
		dropFinishedRuns();
	}
}

//Saves everything that a strategy saw today
void PairEngine::recordTraceRow(size_t bar, double lnA, double lnB) {
	const SignalEngine& signalEngine = signals[(size_t)tracedSignal];
	TraceRow row;

	row.bar = bar;
	row.date = today.date;
	row.lnA = lnA;
	row.lnB = lnB;
	row.alpha = signalEngine.alphaPrior;
	row.beta = signalEngine.betaPrior;
	row.spread = signalEngine.spread;
	row.hasZ = signalEngine.hasZ();
	
	if (row.hasZ) { //not enough days yet
		ZScore zScore = signalEngine.zExact();
		row.z = zScore.z;
		row.zMean = zScore.mean;
		row.zSd = zScore.sd;
	}
	row.johansenOK = johansenOK;
	OUResult ou = signalEngine.gateOU(config.gates.ouWindow, scratch);

	row.hasGate = bar - 1 >= config.gates.ouWindow; 
	
	row.gateMeanReverting = ou.meanReverting;
	row.gateHalfLife = ou.halfLife;
	row.hasFrozenHalfLife = bar - 1 >= config.gates.ouWindow;
	
	if (row.hasFrozenHalfLife) {
		row.frozenHalfLife = frozenHalfLife(bar, signalEngine.alphaPrior, signalEngine.betaPrior, config.gates.ouWindow);
	}
	
	row.sigma = frozenSpreadSigma(bar, signalEngine.betaPrior);
	traceOut->push_back(row);
}

// removes any strategy that can't trade anymore
void PairEngine::dropFinishedRuns() {
	size_t kept = 0;
	for (size_t count = 0; count < activeRuns.size(); count++)
	{
		if (runs[(size_t)activeRuns[count]].active) {
			activeRuns[kept] = activeRuns[count];
			kept += 1;
		} 
		
		
	}
	
	activeRuns.resize(kept);
	
}
	
//what a strategy does on each day
void PairEngine::strategyOnBar(int runIndex, size_t bar) 
{
	Run& run = runs[(size_t)runIndex];
	int date = today.date;
	
	if (run.state == 0 && run.pending == Pending::None && run.config.tradeUntil != 0 && date > run.config.tradeUntil) {
		
		//past last date + no trade-> finished
		run.active = false;
		
		return;
	}
	//its turned off + there isn't a trade to look after
	if (!run.enabled && run.state == 0 && !run.coolOff) 
	{
		return;
	}
	const SignalEngine& signalEngine = signals[(size_t)run.signal];
	bool noZ = !signalEngine.live || !signalEngine.hasZ() || (!signalEngine.zCertainlyFinite() && std::isnan(signalEngine.zExact().z)); //Only does the slow check if quick 1 isn't sure
	
	if (run.state != 0) {
		manageOpenTrade(run, runIndex, bar, signalEngine, noZ);
	}
	else { //no trade yet-> look for 1
		lookForEntry(run, runIndex, bar, signalEngine, noZ);
	}
}


//Update profit then check if its time to sell
void PairEngine::manageOpenTrade(Run& run, int runIndex, size_t bar, const SignalEngine& signalEngine, bool noZ) { 
	if (noZ && config.legacyNanSkip) { //older version skips these days too
		return;
	}
	
	markToClose(run, bar);
	if (!updateHoldZ(run, signalEngine, noZ, bar)) {
		return;
	}
	
	ExitReason reason = exitDue(run, bar);
	
	if (reason != ExitReason::None) {
		queueCloseOrder(run, runIndex, bar, reason);
	}

}


//Adds today's profit on to the total 
void PairEngine::markToClose(Run& run,size_t bar) {
	double fromA = previousCloseA;
	double fromB = previousCloseB;
	
	if (run.markFromFill) {
		fromA = run.entryPriceA;
		fromB = run.entryPriceB;
	}
	run.markFromFill = false;
	book(run, bar, legsPnl(run.state, run.sharesA, today.closeA - fromA, run.sharesB, today.closeB - fromB));
}


//gets z for exit rules (false ->there isn't 1)
bool PairEngine::updateHoldZ(Run& run, const SignalEngine& signalEngine, bool noZ, size_t bar) {
	const TradeParams& tradeParams = run.config.trade;
	double lnA = bars.lnA(bar);
	double lnB = bars.lnB(bar);
	
	if (tradeParams.frozenExit) {
		//uses hedge from the day that this was bought
		double frozenSpread = lnA - (run.alpha0 + run.beta0 * lnB);
		run.zHold = (frozenSpread - run.mean0) / run.sd0;
	}
	else {
		if (noZ) 
		{
			return false;
		}
		run.zHold = signalEngine.zExact().z; //older way
	}
	return true;

}

//picks which exit rule (stop 1st, then target, then timeout)
ExitReason PairEngine::exitDue(const Run& run, size_t bar) 
{
	const TradeParams& tradeParams = run.config.trade;
	size_t spreadIndex = bar - 1;
	
	//DON'T split these 2 lines -> last digit depends on how they're compiled
	const bool target = (run.state == +1 && run.zHold >= -tradeParams.exitZ) || (run.state == -1 && run.zHold <= tradeParams.exitZ);
	const bool stop = (run.state == +1 && run.zHold < -tradeParams.stopZ) || (run.state == -1 && run.zHold > tradeParams.stopZ);
	bool timeout = !target && !stop && run.timeoutDays > 0 && (spreadIndex - run.entryIndex) >= run.timeoutDays;

	if (stop) {
		return ExitReason::Stop;
	}
	if (target)
	{
		return ExitReason::Target;
	}
	if (timeout) {
		return ExitReason::Timeout;
	}
	
	return ExitReason::None;
}

//makes an order to sell both sides of a trade
void PairEngine::queueCloseOrder(Run& run, int runIndex, size_t bar, ExitReason reason) {
	Ticket& order = run.ticket;
	order = Ticket(); //clear last order
	order.action = OrderAction::Close;
	order.reason = reason;
	order.run = runIndex;
	order.direction = run.state;
	order.signalBar = bar;
	
	order.sharesA = run.sharesA;
	order.sharesB = run.sharesB;
	order.refPriceA = today.closeA;
	order.refPriceB = today.closeB;
	order.z = run.zHold;
	pushEvent(EventType::Order, runIndex, bar);
}

//checks if it should buy-> quick checks go 1st
void PairEngine::lookForEntry(Run& run, int runIndex, size_t bar, const SignalEngine& signalEngine, bool noZ) {
	const TradeParams& tradeParams = run.config.trade;
	
	if (noZ || run.pending != Pending::None) {  //Already has an order
		return;
	}
	if (run.coolOff) { // wait for z to go back to normal
		if (signalEngine.absZCertainlyBelow(tradeParams.entryZ)) {
			run.coolOff = false;
			return;
		}
		
		if (std::abs((signalEngine.zExact()).z) < tradeParams.entryZ) {
			run.coolOff = false;
		}
		return; //Can't buy on same day either
	}
	if (signalEngine.absZCertainlyBelow(tradeParams.entryZ)) //normally stops here
	{
		return;
	}
	
	if (!entryAllowed(run, bar)) {
		return;
	}
	
	//might be a trade -> needs exact z from here on
	ZScore zScore = signalEngine.zExact();
	
	
	
	//not too small + not too big (big jump normally means its broken)
	if (!(std::abs(zScore.z) > tradeParams.entryZ && std::abs(zScore.z) < tradeParams.maxEntryZ)) 
	{
		return;
	}
	if (!halfLifeGateOpen(run, signalEngine)) { //slow so its near the end
		return;
	}
	double legBeta = signalEngine.betaPrior;
	
	if (run.useLegBeta) 
	{
		legBeta = run.legBeta;
	}
	if (!(legBeta >= run.config.minBeta && legBeta <= run.config.maxBeta)) { //written w/a ! -> this means NaN's refused too
		run.betaRefusals += 1;
		
		return;
	}
	
	queueOpenOrder(run, runIndex, bar, signalEngine, zScore, legBeta);
	
}

//makes a order to open a new trade
void PairEngine::queueOpenOrder(Run& run, int runIndex, size_t bar, const SignalEngine& signalEngine, const ZScore& zScore, double legBeta) {
	const TradeParams& tradeParams = run.config.trade;
	double lnA = bars.lnA(bar);
	double lnB = bars.lnB(bar);
	
	Ticket& order = run.ticket;

	order = Ticket();
	order.action = OrderAction::Open;
	order.run = runIndex;
	if (zScore.z < 0) { //cheap -> buy, expensive-> sell
		order.direction = 1;
	}
	else {
		order.direction = -1;
	}

	order.signalBar = bar;
	order.sharesA = tradeParams.capital / today.closeA;
	order.sharesB = legBeta * tradeParams.capital / today.closeB;
	order.refPriceA = today.closeA;
	order.refPriceB = today.closeB;
	order.z = zScore.z;
	order.beta = legBeta;
	
	//save hedge-> exits always use the same 1
	run.pendingBeta = legBeta;
	
	if (run.useLegBeta) 
	{
		run.pendingAlpha = (lnA - legBeta * lnB - signalEngine.spread);
	}
	else {
		run.pendingAlpha = signalEngine.alphaPrior;
	}
	run.pendingMean = zScore.mean;
	run.pendingSd = zScore.sd;
	freezeTimeout(run, bar);
	
	order.sigma = frozenSpreadSigma(bar, legBeta);
	pushEvent(EventType::Order, runIndex, bar);
}

//works out how many days a trade gets until its given up on
void PairEngine::freezeTimeout(Run& run, size_t bar) 
{
	const TradeParams& tradeParams = run.config.trade;
	size_t spreadIndex = bar - 1;
	double halfLifeNow = std::numeric_limits<double>::quiet_NaN();
	if (spreadIndex >= run.config.ouWindow) {
		halfLifeNow = frozenHalfLife(bar, run.pendingAlpha, run.pendingBeta, run.config.ouWindow);
	}

	if (tradeParams.timeoutHalfLives > 0.0 && !std::isnan(halfLifeNow) && halfLifeNow >= 0.0)
	{
		//rounds up to a full day
		run.pendingTimeout = (size_t)std::ceil(tradeParams.timeoutHalfLives * halfLifeNow);

		if (run.pendingTimeout < 1) { // at least 1 day
			run.pendingTimeout = 1;
		}
		
	}
	else { //no half-life-> no timeout
		run.pendingTimeout = 0;
	}
}
	
//quick checks that must pass for a trade to open
bool PairEngine::entryAllowed(const Run& run, size_t bar) const {
	if (!run.enabled) {
		return false;
	}
	int date = today.date; 
	if (run.config.tradeFrom != 0 && date < run.config.tradeFrom) {
		return false;
		
	} 
	if (run.config.tradeUntil != 0 && date > run.config.tradeUntil) {
		return false;
	}
	
	if (run.config.noEntryFrom != 0 && date >= run.config.noEntryFrom && date <= run.config.noEntryUntil) { // a new trade isn't allowed between these dates
		return false;
	}
	
	if (bar - 1 < run.config.gateWarmUp) { //not enough history
		return false;
		
	}
	
	if (run.config.useGates && !johansenOK) {
		return false;
	}
	return true;
	
}

//spread has to come back at a good speed 
bool PairEngine::halfLifeGateOpen(const Run& run, const SignalEngine& signalEngine) {
	if (!run.config.useGates || !run.config.useHalfLifeGate)
	{
		return true;
	}

	OUResult ou = signalEngine.gateOU(run.config.ouWindow, scratch);
	return (ou.meanReverting && ou.halfLife >= run.config.minHalfLife && ou.halfLife <= run.config.maxHalfLife);
}
	
// half-life of the last 250 days if they all used today's hedge
double PairEngine::frozenHalfLife(size_t bar, double alpha0, double beta0, size_t window) {
	scratch.resize(window);

	for (size_t count = 0; count < window; count++) { //Oldest-> newest
		size_t pastBar = bar - window + count;
		scratch[count] = bars.lnA(pastBar) - (alpha0 + beta0 * bars.lnB(pastBar));
	}
	return fitOU(scratch, 0, window).halfLife;
}

//How much spread moves in a day (last 60)
double PairEngine::frozenSpreadSigma(size_t bar, double beta0) const {
	size_t window = 60;
	if (bar < window) { //not enough days
		return 0.0;
	}

	double sumReturns = 0;
	double sumSqReturns = 0;
	
	//DON'T change this loop -> last digit depends on how it's compiled
	for (size_t row = bar + 1 - window; row <= bar; row++) 
	{
		double spreadReturn = (bars.lnA(row) - bars.lnA(row - 1)) - beta0 * (bars.lnB(row) - bars.lnB(row - 1));
		sumReturns += spreadReturn;
		sumSqReturns += spreadReturn * spreadReturn;
	}
	double n = (double)window;
	double variance = (sumSqReturns - sumReturns * sumReturns / n) / (n - 1.0);
	
	if (variance > 0.0) {
		return std::sqrt(variance);
	}
	//rounding can make it slightly below 0
	
	return 0.0;
}

//Decides when an order goes through -> now / tomorrow morning
void PairEngine::onOrderEvent(const Event& event) 
{
	Run& run = runs[(size_t)event.run];
	const Ticket& order = run.ticket;
	
	if (order.action == OrderAction::Close) {
		if (config.fill == FillModel::SameClose || order.reason == ExitReason::End) { //an order to sell is always allowed
			fillAtClose(run, event.run, event.bar);
		}
		else { //Has to wait for tomorrow's open
			run.pending = Pending::Exit;
		}
		return;
	}
	
	// an order to buy has to wait for a yes
	run.pending = Pending::AwaitingRisk;
	candidates.push_back(event.run);
	
	
}


//order goes through at today's close price
void PairEngine::fillAtClose(Run& run, int runIndex, size_t bar) {
	run.ticket.fillBar = bar;
	run.ticket.fillPriceA = today.closeA;
	run.ticket.fillPriceB = today.closeB;
	pushEvent(EventType::Fill, runIndex, bar);
}

//answers an order -> yes / no
void PairEngine::resolve(size_t k, bool approved) {
	int runIndex = candidates[k];
	Run& run = runs[(size_t)runIndex];
	if (run.pending != Pending::AwaitingRisk) //already answered
	{
		return;
	}
	
	if (!approved) 
	{
		run.pending = Pending::None;
		
		return;
	}
	
	if (config.fill == FillModel::SameClose) 
	{
		run.pending = Pending::None;
		fillAtClose(run, runIndex, bars.size() - 1);
		drain();
	} else { // Goes through tomorrow

		run.pending = Pending::EntryApproved;
	}
}


//a order's gone through-> starts / ends a trade
void PairEngine::onFillEvent(const Event& event) {
	Run& run = runs[(size_t)event.run];
	const Ticket& fill = run.ticket;
	
	//copy as ticket gets used again
	fills.push_back(fill);
	
	if (fill.action == OrderAction::Open) { 
		applyOpenFill(run, fill);
	}
	else {
		applyCloseFill(run, event.run, fill);
	}
	
}

//Starts a trade w/what was saved in order
void PairEngine::applyOpenFill(Run& run, const Ticket& fill) 
{
	run.state = fill.direction;
	run.sharesA = fill.sharesA;
	run.sharesB = fill.sharesB;
	run.entryIndex = fill.signalBar - 1;
	run.entryFillBar = fill.fillBar;
	run.entryPriceA = fill.fillPriceA;
	run.entryPriceB = fill.fillPriceB;
	run.markFromFill = (config.fill == FillModel::NextOpen);
	run.alpha0 = run.pendingAlpha;
	run.beta0 = run.pendingBeta;
	run.mean0 = run.pendingMean;
	run.sd0 = run.pendingSd;
	run.timeoutDays = run.pendingTimeout;
	run.zEntry = fill.z;
	

	// in case data ends today
	run.zHold = fill.z;
}

//ends a trade + saves a record of it
void PairEngine::applyCloseFill(Run& run, int runIndex, const Ticket& fill) {
	if (config.fill == FillModel::NextOpen && fill.reason != ExitReason::End) { //adds profit made between yesterday's close + today's open
		book(run, fill.fillBar, legsPnl(run.state, run.sharesA, fill.fillPriceA - previousCloseA, run.sharesB, fill.fillPriceB - previousCloseB));
		
	}

	EngineTrade trade = closedTrade(run, runIndex, fill);
	trades.push_back(trade);
	
	if (config.keepDaily) { // costs taken off on last day
		dailyPnl[fill.fillBar - 1] -= trade.cost;
	}
	
	run.state = 0;
	if (fill.reason == ExitReason::Stop || fill.reason == ExitReason::Timeout) { //wait until z's normal b4 buying again
		run.coolOff = true; 
	}
}

// makes a record of a trade that's finished
EngineTrade PairEngine::closedTrade(const Run& run, int runIndex, const Ticket& fill) const {
	const TradeParams& tradeParams = run.config.trade;

	EngineTrade trade;
	trade.run = runIndex;
	trade.signalBar = run.entryIndex + 1;
	trade.entryBar = run.entryFillBar;
	trade.exitBar = fill.fillBar;
	trade.entryDate = bars.date(trade.entryBar);
	trade.exitDate = bars.date(fill.fillBar);
	trade.direction = run.state;
	trade.zEntry = run.zEntry;
	
	trade.zExit = fill.z;
	trade.sharesA = run.sharesA;

	trade.sharesB = run.sharesB;
	trade.entryPriceA = run.entryPriceA;
	trade.entryPriceB = run.entryPriceB;
	trade.exitPriceA = fill.fillPriceA;
	trade.exitPriceB = fill.fillPriceB;
	
	trade.pnl = legsPnl(run.state, run.sharesA, fill.fillPriceA - run.entryPriceA, run.sharesB, fill.fillPriceB - run.entryPriceB);
	
	//cost of buying + selling both sides of a trade
	double entryNotional = run.sharesA * run.entryPriceA + run.sharesB * run.entryPriceB;
	double exitNotional = run.sharesA * fill.fillPriceA + run.sharesB * fill.fillPriceB;
	trade.cost = tradeParams.costBps * (entryNotional + exitNotional) + 4.0 * tradeParams.commissionPerExecution;
	
	trade.netPnl = trade.pnl - trade.cost;
	trade.entryNotional = entryNotional;
	trade.holdingDays = (int)(fill.fillBar - run.entryFillBar);
	trade.reason = fill.reason;
	return trade;
}

/**
 * Running 1 pair
 */


// engine settings that make it act the same as the older version
EngineConfig legacyEngineConfig(const BacktestConfig& config) {
	EngineConfig engineConfig;
	engineConfig.gates = config.gates;
	
	
	//same as the older version
	engineConfig.fill = FillModel::SameClose;
	engineConfig.rebase = 0.0;
	engineConfig.forceCloseAtEnd = true;
	engineConfig.legacyNanSkip = true;
	engineConfig.keepDaily = true;
	return engineConfig;

}

//turns the older type of settings into newer type
StrategyConfig legacyStrategyConfig(const BacktestConfig& config) {
	StrategyConfig strategyConfig;

	strategyConfig.trade = config.trade;
	strategyConfig.useGates = config.useGates;
	strategyConfig.minHalfLife = config.minHalfLife;
	strategyConfig.maxHalfLife = config.maxHalfLife;
	strategyConfig.ouWindow = config.gates.ouWindow;
	strategyConfig.gateWarmUp = std::max(config.gates.johansenWindow, config.gates.ouWindow);
	strategyConfig.tradeFrom = dateToInt(config.tradeFrom); //Empty -> no limit
	strategyConfig.tradeUntil = dateToInt(config.tradeUntil);
	
	return strategyConfig;
}
	
//goes through every day of a pair + returns its trades
EngineRunResult runPairEngine(const PairData& data, const BacktestConfig& config) {
	if (data.n < 2) {
		throw std::runtime_error("fewer than 2 common days: " + data.nameA + " / " + data.nameB);
	}
	PairEngine engine(legacyEngineConfig(config));
	int signal = engine.addKalmanSignal(config.kalman, config.zWindow);
	engine.addRun(signal, legacyStrategyConfig(config));
	engine.dailyPnl.reserve(data.n - 1);
	
	
	//there's only a single pair -> every order gets a yes
	for (size_t day = 0; day < data.n; day++) 
	{
		engine.onBar(barAt(data, day));
		if (engine.candidateCount()) 
		{
			engine.approveAll();
		}
	} 
	
	engine.finish();
	
	EngineRunResult out;
	out.trades = std::move(engine.trades);
	out.dailyPnl = std::move(engine.dailyPnl);
	return out;
	
}
