#pragma once

#include <cstddef>
#include <limits>
#include <string>
#include <vector>
#include "Backtest.h"
#include "Cointegration.h"
#include "Filters.h"
#include "Kalman.h"
#include "Market.h"
#include "Signals.h"
#include "Trading.h"
	
//Runs a pair 1 day at a time so it can't see future prices-> also much faster than older version
/**
 * Events
 */

//The 3 types of event
enum class EventType : unsigned char { 
	
	Bar,
	
	Order,
	Fill
};  //new day -> order-> order goes through

//if a order's to buy / sell
enum class OrderAction : unsigned char {
	Open,
	Close
};

//why a trade closed
enum class ExitReason : unsigned char {
	None,
	Target,
	Stop,
	Timeout,
	End
};

//SameClose-> buys at price that made signal, NextOpen ->buys next morning (more realistic)
enum class FillModel : unsigned char {
	SameClose,
	NextOpen
};

const char* exitReasonName(ExitReason reason);

//a message that says what happened + who its for
struct Event
{
	EventType type = EventType::Bar;
	int run = 0; //which strategy
	size_t bar = 0;
};

//an order + its fill-> each strategy only has 1 at a time
struct Ticket {
	OrderAction action = OrderAction::Open;
	ExitReason reason = ExitReason::None; //Only set when closing
	int run = 0;
	int direction = 0; //1 = long A short B, -1 = other way
	size_t signalBar = 0; //day it was decided
	size_t fillBar = 0; //Day it went through
	double sharesA = 0;
	double sharesB = 0;
	double refPriceA = 0;
	double refPriceB = 0; //prices when it was decided
	double fillPriceA = 0;
	double fillPriceB = 0;
	double z = 0;
	double beta = 0; //hedge ratio

	//How much spread moves in a day -> used to pick size
	double sigma = 0;
	
	
};


//fixed size queue-> 64 is plenty as only a few events happen a day
class EventQueue {

public:
	//adds an event to the end
	void push(const Event& event) {
		//wraps back round to start
		ring[tail & MASK] = event;
		
		tail += 1;
	}
	
	//Takes the 1st event out-> false if there isn't 1
	bool pop(Event& event) {
		if (head == tail) { //empty
			return false;
		}
		
		const Event& next = ring[head & MASK];

		//copied 1 at a time as this is faster than all at once
		event.type = next.type;
		event.run = next.run;
		event.bar = next.bar;
		head += 1;
		
		return true;
	}
	
	
private:
	static constexpr size_t CAPACITY = 64; //Must be a power of 2
	static constexpr size_t MASK = CAPACITY - 1;
	Event ring[CAPACITY];
	size_t head = 0;
	size_t tail = 0;
};

//a day of prices for both sides of a pair
struct BarData 
{
	int date = 0; //20230104
	double openA = 0;
	double openB = 0; //NaN -> no open so use close
	double closeA = 0;
	double closeB = 0;
	double lnA = 0;
	double lnB = 0;
};

/**
 * Past prices
 */

//only remembers the last so many days ->new day replaces oldest
class BarRing {
public:
	void init(size_t capacity); //rounds up to a power of 2
	
	//adds a day-> replaces oldest when its full
	void push(double lnA,double lnB, int date) {
		ringLnA[count & mask] = lnA;
		ringLnB[count & mask] = lnB;
		ringDate[count & mask] = date;
		count += 1;
	}
	
	
	//every day seen (not how many are held)
	size_t size() const { 
		return count;
	}
	
	size_t capacity() const { //most days it can hold
		return mask + 1;
		
	}
	
	//Bar counts from the pair's 1st day
	double lnA(size_t bar) const 
	{
		return (ringLnA[bar & mask]);
	}
	double lnB(size_t bar) const { //log price of B
		return ringLnB[bar & mask];
		
		
	}
	int date(size_t bar) const {
		return ringDate[bar & mask];
	}
	
private:
	std::vector<double> ringLnA;
	std::vector<double> ringLnB;
	std::vector<int> ringDate;
	size_t mask = 0;
	size_t count = 0; //mask = size - 1
	
};

/**
 * Signals
 */


//a z + what it was worked out from
struct ZScore {
	double z;
	double mean;
	double sd; //z = (spread - mean) / sd
};

//A hedge model + all of its past spreads
class SignalEngine {

public:
	//The 3 different ways of getting a hedge
	enum class Kind : unsigned char {
		Kalman,
		Static,
		RollingOls
	};
	
	void startKalman(const KalmanParams& params, size_t zWindow, size_t historyWindow);
	void startRollingOls(size_t window, size_t zWindow, size_t historyWindow);
	void seed(double lnA0, double lnB0); //sets up from 1st day
	void startStatic(double alpha, double beta, const BarRing& bars, size_t zWindow, size_t historyWindow, double trainingSd = 0.0); //trainingSd above 0 -> z just uses that instead
	
	void onBar(double lnA, double lnB); //works out today's spread
	void commit(const BarRing& bars); // saves today's spread-> only after trades are decided
	
	
	double alphaPrior = 0;
	double betaPrior = 0;
	double spread = 0; //from b4 today's price
	bool live = false; //false-> engine skips it
	
	
	//true once there's enough days to get a z
	bool hasZ() const 
	{
		return fixedZ || count >= zLookback;
		
	}
	

	//quick check -> true means its definitely below, false means not sure
	bool absZCertainlyBelow(double limit) const;
	
	//True if today's z is definitely a number
	bool zCertainlyFinite() const {
		return fastOk;
	}
	

	ZScore zExact() const; //Slow but exact z
	OUResult gateOU(size_t window, std::vector<double>& scratch) const;  //half-life from past spreads
	
private:
	void resetHistory(size_t zWindow, size_t historyWindow);
	void refreshSums();

	//spread from day k
	double past(size_t k) const {
		return (spreadHistory[k & historyMask]);
		
	}
	
	Kind kind = Kind::Kalman;
	KalmanParams kalmanParams;
	KalmanFilter filter{};
	double staticAlpha = 0;
	double staticBeta = 1;
	bool fixedZ = false; //true-> z = spread / fixedSd
	double fixedSd = 0;
	
	
	//totals for rolling OLS-> dont have to add up all days again 
	size_t olsWindow = 750;
	size_t olsCount = 0;
	size_t olsSinceRebuild = 0;
	double centreX = 0;
	double centreY = 0;
	double sumX = 0;
	double sumY = 0;
	double sumXX = 0;
	double sumXY = 0;
	void rebuildOls(const BarRing& bars);
	
	size_t zLookback = 60; //Days in z window
	double invZLookback = 1.0 / 60.0; //multiplying's faster than dividing
	std::vector<double> spreadHistory;
	size_t historyMask = 0;
	size_t count = 0;
	
	//Totals for z window (kept close to 0-> they stay accurate)
	double centre = 0;
	double sum = 0;
	double sumSq = 0;
	size_t sinceRefresh = 0;

	//True if the quick z's ok to use today
	bool fastOk = false;
	double fastVariance = 0;
	double fastDeviation = 0;
};


/**
 * Cointegration gate
 */

//cointegration test on last 750 days -> quick test 1st + full test if its too close
class RollingJohansen 
{
public:
	void start(const GateParams& params);
	bool onBar(const BarRing& bars, size_t t); //returns true if gate's open
	size_t tests = 0;
	size_t exactTests = 0;
	bool checkEveryTest = false; //only used by verify
	double worstGap = 0; //Biggest difference seen 
	size_t verdictMismatches = 0; // should always be 0
	
private:
	void zeroSums();
	
	void addRow(const BarRing& bars, size_t row, double sign); //1 adds a row, -1 takes it away
	void rebuild(const BarRing& bars, size_t t);
	bool test(const BarRing& bars, size_t t);
	MomentMatrices momentsFromSums(double n, double meanDA, double meanDB) const;
	bool quickVerdict(const MomentMatrices& S, double product, double meanDA, double meanDB, double n, bool& verdict) const;
	void compareWithExact(const BarRing& bars, size_t t,double n, double product, bool verdict);
	bool exactVerdict(const BarRing& bars, size_t t);
	JohansenResult exactTest(const BarRing& bars, size_t t);
	
	size_t window = 750;
	size_t recomputeEvery = 5;
	size_t warmUp = 750;
	int closeAfter = 4;
	
	//fails in a row to close + passes in a row to open
	int openAfter = 3;
	bool gateOpen = false;
	int failStreak = 0;
	int passStreak = 0;
	double centreA = 0;
	double centreB = 0;
	
	//totals for a test-> D = daily change, Y = level previous day
	double sumD[2] = {0, 0};
	double sumY[2] = {0, 0};
	double sumDD[3] = {0, 0, 0};
	double sumYY[3] = {0, 0, 0};
	double sumDY[4] = {0, 0, 0, 0};
	size_t sinceRebuild = 0;
	std::vector<double> scratchA;
	std::vector<double> scratchB;

	//Limits of quick test-> past these a answer's certain
	double productPass = 0;
	double productFail = 0;
};

	
/**
 * Settings + trades
 */

//all of the settings for a strategy
struct StrategyConfig {
	TradeParams trade;
	bool useGates = true;

	double minHalfLife = 0.5;
	double maxHalfLife = 30.0; //Trading days
	
	size_t ouWindow = 250;
	size_t gateWarmUp = 750; //days needed b4 1st trade
	int tradeFrom = 0;
	int tradeUntil = 0;   //0 -> no limit
	double minBeta = -std::numeric_limits<double>::infinity(); //hedge ratio must be between these
	double maxBeta = std::numeric_limits<double>::infinity(); //off unless set
	int noEntryFrom = 0;
	int noEntryUntil = 0;  //no new trades  between these
	bool useHalfLifeGate = true;
	
};

//a trade  thats finished + how it went
struct EngineTrade {
	int run = 0;
	size_t signalBar = 0; // day it was decided 
	size_t entryBar = 0;
	size_t exitBar = 0; //days it was bought + sold
	int entryDate = 0;
	int exitDate = 0;
	int direction = 0; // 1 = long, -1 = short
	double zEntry = 0;
	double zExit = 0;
	double sharesA = 0;
	double sharesB = 0;
	double entryPriceA = 0;
	double entryPriceB = 0;
	double exitPriceA = 0;
	double exitPriceB = 0;
	
	double pnl = 0;
	double cost = 0;
	double netPnl = 0;
	double entryNotional = 0; //net = after costs
	int holdingDays = 0;
	ExitReason reason = ExitReason::None;
};

//turns it into the older type of trade
PairTrade toPairTrade(const EngineTrade& trade);

//everything strategy saw on 1 day-> saved by "BackTester trace"
struct TraceRow {
	
	size_t bar = 0;
	
	
	int date = 0;
	double lnA = 0;
	double lnB = 0;
	double alpha = 0;
	
	double beta = 0;
	double spread = 0;
	bool hasZ = false; //false-> not enough days yet
	double z = 0;
	double zMean = 0;
	double zSd = 0;
	bool johansenOK = false;
	bool hasGate = false;
	bool gateMeanReverting = false;
	double gateHalfLife = 0;
	bool hasFrozenHalfLife = false;
	double frozenHalfLife = 0;
	double sigma = 0;
};

//settings for the whole engine
struct EngineConfig {
	
	GateParams gates;
	FillModel fill = FillModel::SameClose;
	
	// Both prices start at this so filter doesnt care about price-> 0 = off
	double rebase = 0.0;
	//closes any trade thats still open at the end
	bool forceCloseAtEnd = true;
	
	//Skips days w/no z like the older version does
	bool legacyNanSkip = true;
	bool keepDaily = true;
	size_t historyBars = 1024;  //days of prices kept
};

/**
 * Engine
 */
	

//goes through a pair a day at a time-> can have lots of strategies on it
class PairEngine 
{
	

public:
	explicit PairEngine(const EngineConfig& engineConfig);
	

	//must be added b4 1st day (static can be added anytime)
	int addKalmanSignal(const KalmanParams& params, size_t zWindow);
	int addRollingOlsSignal(size_t olsWindow, size_t zWindow);
	int addStaticSignal(double alpha, double beta, size_t zWindow, double fixedSd = 0.0);
	void restartStaticSignal(int signal, double alpha, double beta, size_t zWindow, double fixedSd = 0.0);
	void stopSignal(int signal);
	
	int addRun(int signal, const StrategyConfig& strategyConfig); //adds a strategy using that signal
	
	
	//false-> no new trades but current 1 can finish
	void setRunEnabled(int runIndex, bool enabled);
	void setRunLegBeta(int runIndex, bool use, double beta); //use this hedge instead of signal's
	
	//Ways to change a strategy from outside of an engine
	void clearCoolOff(int runIndex);
	bool cancelPendingEntry(int runIndex); // true if there was 1 to cancel
	void flattenRun(int runIndex); //forget trade completely
	
	//only way in ->give it 1 day + it does rest
	void onBar(const BarData& bar) {
		previousCloseA = today.closeA; //save yesterday's b4 its replaced
		previousCloseB = today.closeB;
		today = bar;
		processBar();
	}
	//how many orders need a yes / no
	size_t candidateCount() const 
	{
		return candidates.size();
	}

	const Ticket& candidate(size_t k) const { //1 of the orders thats waiting

		return runs[(size_t)candidates[k]].ticket;
	}
	void resolve(size_t k, bool approved); //Say yes or no to an order
	void approveAll() { //says yes to every order thats waiting
		
		for (size_t count = 0; count < candidates.size(); count++) 
		{
			resolve(count, true);
		}
		
		
	}
	void finish(); //no more days
	
	//what happened today e.g orders that went through 
	const std::vector<Ticket>& fillsThisBar() const {
		return fills;
		
	}
	double markThisBar(int runIndex) const //profit a strategy made today
	{
		return runs[(size_t)runIndex].markToday;
	}
	
	//trades missed as the hedge was too big / small
	size_t betaRefusals(int runIndex) const {
		
		return runs[(size_t)runIndex].betaRefusals;
		
	}
	
	//Results of whole run
	std::vector<EngineTrade> trades; //in order they closed 
	std::vector<double> dailyPnl; //1 per day after the 1st
	//times the close was used as there was no open
	size_t closeFallbackFills = 0;
	
	//Saves every day of a signal (slow so off normally)
	void traceSignal(int signal, std::vector<TraceRow>* out) { 
		tracedSignal = signal;
		traceOut = out;
	}
	
	const BarRing& history() const  //past prices
	{ 
		return bars;
	}
	const RollingJohansen& gate() const { //cointegration test
		return johansen;
	} 
	
	RollingJohansen& gateForVerify() //Verify needs to change it
	{
		return johansen;
	}
private:
	
	//the stage that an order's up to
	enum class Pending : unsigned char {
		None,
		AwaitingRisk,
		EntryApproved,
		Exit
	};
	
	//a strategy + everything about its current trade
	struct Run {
		int signal = 0;
		
		StrategyConfig config;
		bool active = true;  //false -> finished for good
		bool enabled = true;
		bool useLegBeta = false;
		double legBeta = 1.0;
		int state = 0; //0 = no trade, 1 = long, -1 = short
		//Waiting for z to go back to normal after a stop
		bool coolOff = false;
		Pending pending = Pending::None;
		Ticket ticket;
		double sharesA = 0;
		double sharesB = 0;
		size_t entryIndex = 0; //day it was decided
		size_t entryFillBar = 0;
		double entryPriceA = 0;
		double entryPriceB = 0;
		bool markFromFill = false; //1st profit runs from buy price not yesterday's close
		double alpha0 = 0;
		double beta0 = 0;
		double mean0 = 0;
		double sd0 = 0; //saved when a trade opened + dont change after
		double zEntry = 0;
		double zHold = 0; //last z that was checked
		size_t timeoutDays = 0; //0 -> no timeout
		double pendingAlpha = 0;
		double pendingBeta = 0;
		double pendingMean = 0;
		double pendingSd = 0;
		size_t pendingTimeout = 0; //saved w/order until it goes through
		double markToday = 0; //Today's profit
		size_t betaRefusals = 0; //trades missed due to hedge ratio
		
	};
	
	void processBar();
	void onBarEvent(size_t bar);
	void recordTraceRow(size_t bar, double lnA, double lnB);
	void dropFinishedRuns();
	void onOrderEvent(const Event& event);
	void onFillEvent(const Event& event);
	void applyOpenFill(Run& run, const Ticket& fill);
	void applyCloseFill(Run& run, int runIndex, const Ticket& fill);
	EngineTrade closedTrade(const Run& run, int runIndex, const Ticket& fill) const;
	void drain();
	void pushEvent(EventType type, int runIndex, size_t bar);
	void fillAtClose(Run& run, int runIndex, size_t bar);
	
	void startFirstBar(const BarData& bar);
	void fillPendingAtOpen(const BarData& bar, size_t t);

	void strategyOnBar(int runIndex, size_t bar);
	void manageOpenTrade(Run& run, int runIndex, size_t bar, const SignalEngine& signalEngine, bool noZ);
	void markToClose(Run& run, size_t bar);
	bool updateHoldZ(Run& run, const SignalEngine& signalEngine, bool noZ, size_t bar);
	static ExitReason exitDue(const Run& run, size_t bar);
	void queueCloseOrder(Run& run, int runIndex, size_t bar, ExitReason reason);
	void lookForEntry(Run& run, int runIndex, size_t bar, const SignalEngine& signalEngine, bool noZ);
	void queueOpenOrder(Run& run, int runIndex, size_t bar, const SignalEngine& signalEngine, const ZScore& zScore, double legBeta);
	void freezeTimeout(Run& run, size_t bar);
	bool entryAllowed(const Run& run, size_t bar) const;
	
	bool halfLifeGateOpen(const Run& run, const SignalEngine& signalEngine);
	double frozenHalfLife(size_t bar, double alpha0, double beta0, size_t window);
	
	double frozenSpreadSigma(size_t bar, double beta0) const;
	void book(Run& run, size_t bar, double amount);

	EngineConfig config;
	BarRing bars;
	
	BarData today{};
	double previousCloseA = 0;
	double previousCloseB = 0;
	bool marksDirty = false; //if any profit  needs set back to 0
	double rebaseOffsetA = 0;
	double rebaseOffsetB = 0; //taken off log prices
	RollingJohansen johansen;
	bool johansenOK = false;
	std::vector<SignalEngine> signals;
	std::vector<Run> runs;
	std::vector<int> activeRuns;  //ones that can still trade
	std::vector<int> candidates; //waiting for a yes or no
	std::vector<Ticket> fills; //today's orders that went through
	EventQueue queue;
	size_t historyWindow = 250;
	bool dailyTouched = false;
	std::vector<double> scratch; //reused so its not made every time 
	int tracedSignal = -1; //-1 = off
	std::vector<TraceRow>* traceOut = nullptr;
	
};

//everything that comes out of a run 
struct EngineRunResult {
	std::vector<EngineTrade> trades;
	std::vector<double> dailyPnl;
};

//runs 1 pair w/1 strategy-> same as runBacktest but newer
EngineRunResult runPairEngine(const PairData& data, const BacktestConfig& config);
EngineConfig legacyEngineConfig(const BacktestConfig& config);
StrategyConfig legacyStrategyConfig(const BacktestConfig& config);
	
//gets a day of prices out of arrays
inline BarData barAt(const PairData& data, size_t t) {
	
	BarData bar;
	
	bar.date = data.date[t];
	bar.openA = data.openA[t];
	bar.openB = data.openB[t];
	bar.closeA = data.closeA[t];
	bar.closeB = data.closeB[t];
	bar.lnA = data.lnA[t];
	bar.lnB = data.lnB[t];
	return bar;
	
}

