#include "Research.h"
#include "Holdout.h"
#include "Market.h"
#include "Screen.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <unordered_map>

/**
 * Arms
 */
	
//full name of a arm-> used in reports
const char* armName(int arm) {
	switch (arm) {
		case ARM_KALMAN:
			return "kalman";
		
		case ARM_STATIC:
			return "static";
		case ARM_KALMAN_STATIC_LEGS:
			return "kalman_static_legs";
		case ARM_ROLLING_OLS:
			return "rolling_ols";
		
		case ARM_STATIC_TRAIN_Z:
			return "static_train_z";
		default:
			return "";
	}
	
}

//Gets the short name of an arm -> used by --arms
const char* armLabel(int arm) 
{
	switch (arm) {
		case ARM_KALMAN:
			return "K";
		
		case ARM_STATIC:
			return "S";
		
		case ARM_KALMAN_STATIC_LEGS:
			return "KS";
		case ARM_ROLLING_OLS:
			return "SR";
		case ARM_STATIC_TRAIN_Z:
			return "ST";
		default:
			return "";
	}
}

//works out the Sharpe etc between 2 dates
PortfolioMetrics portfolioMetrics(const std::vector<DailyRow>& daily, double capital, int from, int until) {
	PortfolioMetrics metrics;
	double sum = 0;
	double sumSq = 0;
	double equity = 0;
	double peak = 0;
	for (const DailyRow& thisRow : daily)
	{
		if (thisRow.date >= from && (until == 0 || thisRow.date <= until)) { //0 -> no end date
			double dayReturn = thisRow.pnl / capital;
			metrics.days += 1;
			metrics.pnl += thisRow.pnl;
			sum += dayReturn;
			sumSq += dayReturn * dayReturn;
			equity += dayReturn; //add as capital never changes

			if (equity > peak) { //Starts at 0 so loss on 1st day counts too
				peak = equity;
				
			}
			
			if (peak - equity > metrics.maxDrawdown) {
				metrics.maxDrawdown = peak - equity;
			}
		}
	}
	if (metrics.days < 2) { //needs at least 2 days
		return metrics;
	}

	double n = (double)metrics.days;
	double mean = sum / n;
	double variance = (sumSq - n * mean * mean) / (n - 1.0);
	double sd = 0.0;
	
	if (variance > 0.0) { // Cant square root a negative
		sd = std::sqrt(variance);
	}
	metrics.annualReturn = mean * 252.0;
	metrics.annualVol = sd * std::sqrt(252.0);
	if (sd > 0.0) {
		metrics.sharpe = mean / sd * std::sqrt(252.0);
	} else { 
		metrics.sharpe = 0.0;
	}
	
	//how far out Sharpe could be by luck
	metrics.sharpeSE = std::sqrt((1.0 + 0.5 * metrics.sharpe * metrics.sharpe / 252.0) / (n / 252.0));
	return metrics;
	
	
}
namespace {


/**
 * Reading files
 */

//when a share joined index + if its in finance
struct Member {
	int dateAdded = 0;
	bool financial = false;
	
};

//reads date that each share joined the index
std::unordered_map<std::string, Member> readMembers(const std::string& file) {
	std::unordered_map<std::string, Member> members;
	std::ifstream input(file);

	if (!input) 
	{
		throw std::runtime_error("couldnt open the index membership file: " + file);
	}
	std::string line;
	std::getline(input, line); //skip header
	
	//goes through every share in the file
	while (std::getline(input, line)) {
		if (!line.empty() && line.back() == '\r') { //windows line ending
			line.pop_back();
		}
		
		if (!line.empty()) {
			size_t comma1 = line.find(',');
			size_t comma2 = line.find(',', comma1 + 1);

			if (comma1 == std::string::npos || comma2 == std::string::npos) {
				throw std::runtime_error("bad row in " + file + ": " + line);
			} 
			Member member;
			
			member.dateAdded = dateToInt(line.substr(comma1 + 1, comma2 - comma1 - 1));
			member.financial = line.substr(comma2 + 1) == "Financials"; //rest of a row
			members[line.substr(0, comma1)] = member;
		}
	}
	
	return members;
	
}

//A mistake in prices + how to fix it
struct DataFix {
	
	std::string ticker;
	std::string action;

	//start-> prices b4 date are bad, drop-> dont use at all
	std::string reason;
	int date = 0;

};


//reads the list of bad prices that need fixed
std::vector<DataFix> readDataFixes(const std::string& file) {
	std::vector<DataFix> fixes;
	if (file.empty()) { //no file ->no fixes
		return fixes;
	}
	
	std::ifstream input(file);
	if (!input) {
		throw std::runtime_error("couldnt open the data fixes file: " + file);
	}
	std::string line;
	//Skip  header
	std::getline(input, line);
	
	while (std::getline(input, line)) 
	{
		if (!line.empty() && line.back() == '\r') { 
			line.pop_back();
		}

		if (!(line.empty() || line[0] == '#')) {
			size_t comma1 = line.find(',');
			size_t comma2 = line.find(',', comma1 + 1);
			size_t comma3 = line.find(',', comma2 + 1);
			if (comma1 == std::string::npos || comma2 == std::string::npos || comma3 == std::string::npos) 
			{
				throw std::runtime_error("bad row in " + file + ": " + line);
			}
			
			DataFix fix;
			
			fix.ticker = line.substr(0, comma1);
			
			fix.action = line.substr(comma1 + 1, comma2 - comma1 - 1);
			fix.date = dateToInt(line.substr(comma2 + 1, comma3 - comma2 - 1));
			fix.reason = line.substr(comma3 + 1); //rest of the row
			
			if (fix.action != "start" && fix.action != "drop") {
				throw std::runtime_error("unknown data fix action: " + line);
				
			}
			fixes.push_back(fix);
		}
	}
	return fixes;
}


/**
 * Data that's kept
 */

//result of testing a pair for a window
struct ScreenRow {
	int pair = 0;
	int window = 0;
	size_t bars = 0;
	bool member = false;
	bool enoughHistory = false;
	bool selected = false; 
	PairScreen screen;  //empty if it wasn't tested
};

//A trade thats open right now
struct Position {

	bool open = false;
	double scale = 0;//X engine's normal size
	double reservedGross = 0;
	double reservedA = 0;
	double reservedB = 0; //taken from limits
	double shortNotional = 0; //pay to borrow this
	double unitSharesA = 0;
	
	double unitSharesB = 0;
	double grossPnl = 0;

	double cost = 0;
	double borrow = 0;  //totals so far
	size_t entryBar = 0;
	PortfolioTrade trade;

};

//an order thats waiting for a yes / no
struct Candidate {
	int pair = 0;
	size_t index = 0;
	double absZ = 0; //biggest goes  1st
	std::string label; //used if its a draw
};

// size thats been picked for a order
struct OrderSize {
	double scale = 0.0;
	double gross = 0.0;
	bool approved = true;
	bool shrunk = false; //made smaller to fit limit
};

//All of trades + money for an arm
struct Book {
	std::vector<Position> positions; //1 per pair
	std::vector<double> pendingScale;
	std::vector<double> pendingGross;
	std::vector<double> pendingA;
	std::vector<double> pendingB;  //waiting to go through tomorrow
	std::vector<int> pendingWindow;
	std::vector<char> pendingActive; //1 if there's an order waiting
	
	//total for each share as it can be in lots of pairs
	std::vector<double> tickerGross;
	double reservedGross = 0;
	double openNotional = 0;
	int openCount = 0;
	double dayPnl = 0;
	double dayCost = 0;
	double dayBorrow = 0; //today's totals
	std::vector<Candidate> candidates;
};

//Everything that belongs to a pair
struct Slot {
	PairSpec spec;
	PairData data;
	size_t nextBar = 0;
	std::unique_ptr<PairEngine> engine;
	int runOfArm[ARM_COUNT] = {-1, -1, -1, -1, -1}; //-1 = none
	std::vector<int> armOfRun; //other way round
	int staticSignal = -1;
	int staticZSignal = -1;
	int memberFrom = 0; //date both were in index
	bool financial = false;
	bool control = false;
	int tickerA = 0;
	int tickerB = 0;
	int window = -1;
	bool selected = false;
	bool ended = false; // past last window
	bool everEligible = false;
	bool everSelected = false;
	size_t fillsHandled = 0;
	int openPositions = 0; //no. of arms that have a trade in it
};

//kept separate as every pair's checked each day (faster)
struct BarClock {

	int nextDate = -1; //-1 = no days left
	int lastDate = -1;
	int sessionsWithoutBar = 0;
};


/**
 * Small functions
 */

std::string tickerOf(const std::string& file) //"Data/Input/v_Data.csv" -> "v"
{
	size_t slash = file.find_last_of('/');
	std::string name = "";

	if (slash == std::string::npos) {
		name = file;
	}
	else {
		name = file.substr(slash + 1);
	}
	
	size_t cut = name.find("_Data");
	
	if (cut == std::string::npos) {
		return name;
	}
	return (name.substr(0, cut));
}

//adds dates of a pair to list of all trading days
void mergeCalendar(std::vector<int>& calendar, const int* dates, size_t count) {
	size_t i = 0;
	bool subset = true;

	for (size_t second = 0; second < count && subset; second++) 
	{
		while (i < calendar.size() && calendar[i] < dates[second]) { //both are sorted ->never has to go back
			i += 1;
		}
		
		if (i == calendar.size() || calendar[i] != dates[second]) { //new date
			subset = false;
		}
	}

	if (subset) 
	{ 
		return;
	}
	std::vector<int> merged;
	merged.reserve(calendar.size() + count);
	

	//joins both of lists together w/o repeats
	std::set_union(calendar.begin(), calendar.end(), dates, dates + count, std::back_inserter(merged));
	calendar.swap(merged);
}



const int DAYS_IN_MONTH[13] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31}; //0 isnt used so January = 1
	
//Every 4 years but not every 100 (unless its every 400)
bool isLeapYear(int year) {
	return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

//Gets the previous day e.g 20090101 -> 20081231
int dayBefore(int date) {
	int year = date / 10000;
	int month = (date / 100) % 100;
	int day = date % 100;
	day -= 1;
	
	if (day < 1) { // last month
		month -= 1;
		
		if (month < 1) { // Last year
			month = 12;
			year -= 1;
		}

		if (month == 2 && isLeapYear(year))
		{
			day = 29;
		}
		else 
		{
			day = DAYS_IN_MONTH[month];
		}
		
	}
	
	//puts it back into a single number
	return year * 10000 + month * 100 + day;
}
	
//gets the next day e.g 20151231 -> 20160101
int dayAfter(int date) { 
	int year = date / 10000;
	int month = (date / 100) % 100;
	int day = date % 100;
	int last = 0;
	if (month == 2 && isLeapYear(year))
	{
		last = 29;
	}
	else {
		last = DAYS_IN_MONTH[month];
	}
	day += 1;
	if (day > last) {
		day = 1;
		month += 1;
		if (month > 12) 
		{
			month = 1;
			year += 1;
		}
		
	} 
	return year * 10000 + month * 100 + day;
}

//Copies totals of a position into its trade
void copyTotalsToTrade(Position& position) {
	position.trade.grossPnl = position.grossPnl;
	position.trade.cost = position.cost;
	position.trade.borrow = position.borrow;
	position.trade.netPnl = position.grossPnl - position.cost - position.borrow;
	
}

//order won't go through ->give back its limits
void releasePending(Book& book, const Slot& slot, size_t pairIndex) {
	book.reservedGross -= book.pendingGross[pairIndex];
	book.tickerGross[(size_t)slot.tickerA] -= book.pendingA[pairIndex];
	book.tickerGross[(size_t)slot.tickerB] -= book.pendingB[pairIndex];
	book.pendingActive[pairIndex] = 0;
}

/**
 * Study
 */

//the whole run ->every pair, arm + day of it
struct Study 
{
	const ResearchConfig& config;
	ResearchResult& result;
	std::vector<Slot> slots;
	std::vector<BarClock> clocks;
	Book books[ARM_COUNT];
	std::vector<int> windowStarts;
	int endSentinel = 0; //day after last window 
	std::vector<ScreenRow> screenRows;
	std::vector<double> trainA;
	std::vector<double> trainB;
	std::vector<double> scratch; //reused so they're not made every time
	std::unordered_map<std::string, int> tickerIds;
	
	StrategyConfig strategyFor(const Slot& slot) const;
	void addRun(Slot& slot, int arm,int signal);
	void screenTraining(const BarRing& history, size_t firstTrainBar, size_t trainBars, ScreenRow& row);
	void withdrawPending(Slot& slot, int pairIndex);
	void switchStaticArm(Slot& slot, int arm, int& signal, const OlsFit& ols, double fixedSd, bool selected, bool wasSelected);
	void switchArms(Slot& slot, const OlsFit& ols, bool selected,bool wasSelected);
	void startWindow(Slot& slot, int pairIndex, int window);
	void openPosition(Slot& slot, int pairIndex, int arm, const Ticket& fill, double unitNotionalA, double unitNotionalB);
	void recordExit(const Slot& slot, Book& book, Position& position, const Ticket& fill, double unitNotionalA, double unitNotionalB) const;
	void accrueBorrow(Book& book, Position& position) const;
	void recordMark(int arm, int date, double pnl, Book& book, Position& position);
	void releasePosition(int arm, Book& book, Slot& slot, Position& position);
	void queueCandidates(const Slot& slot, int pairIndex);
	void applyFills(Slot& slot, int pairIndex, int date, bool marksToo);
	void strand(Slot& slot, int pairIndex, int date);
	void sortCandidates(Book& book) const;
	OrderSize sizeOrder(const Book& book, const Slot& slot, const Ticket& ticket, double unitNotionalA, double unitNotionalB, ArmResult& armResult) const;
	void decide(int arm, int date);
	
	void buildWindows();
	EngineConfig buildEngineConfig() const;
	int tickerId(const std::string& file);
	void buildSlot(Slot& slot, const PairSpec& spec, const Market& market, const std::unordered_map<std::string, Member>& members);
	void buildEngine(Slot& slot, const EngineConfig& engineConfig);
	std::vector<int> buildSlots(const std::vector<PairSpec>& specs, const Market& market, const std::unordered_map<std::string, Member>& members);
	void sizeBooks();
	void feedBars(int date);
	void strandQuietPairs(int date);
	void closeDay(int date);
	void runDay(int date);
	void wrapUpArm(int arm);
	void wrapUp();
	void writeScreenCsv() const;
	
	//starts a study w/its settings + somewhere to put the results
	Study(const ResearchConfig& researchConfig, ResearchResult& researchResult) : config(researchConfig), result(researchResult) {
	}
	
};

//gets settings for a pair
StrategyConfig Study::strategyFor(const Slot& slot) const {
	StrategyConfig strategyConfig = legacyStrategyConfig(config.base);
	
	strategyConfig.tradeFrom = 0;
	

	//turned on + off by window  instead
	strategyConfig.tradeUntil = 0;
	strategyConfig.minBeta = config.minBeta;
	strategyConfig.maxBeta = config.maxBeta;
	strategyConfig.useHalfLifeGate = config.halfLifeGate;
	if (slot.financial) {
		//checked on the day that its decided not day its bought
		if (config.fill == FillModel::NextOpen) {
			strategyConfig.noEntryFrom = config.banSignalFrom;
			strategyConfig.noEntryUntil = config.banSignalUntil;
		} 
		else {
			strategyConfig.noEntryFrom = config.banFrom;
			strategyConfig.noEntryUntil = config.banUntil;
		}
	}
	return strategyConfig;
}


// adds a strategy to a pair for an arm
void Study::addRun(Slot& slot, int arm, int signal) {
	slot.runOfArm[arm] = slot.engine->addRun(signal, strategyFor(slot));
	
	// off until the pair passes test
	slot.engine->setRunEnabled(slot.runOfArm[arm], false);
	
	if ((size_t)slot.runOfArm[arm] >= slot.armOfRun.size()) {
		slot.armOfRun.resize((size_t)slot.runOfArm[arm] + 1, -1);
		
	}

	slot.armOfRun[(size_t)slot.runOfArm[arm]] = arm;
	
}
	
	
/**
 * New window
 */

//Finds the 1st day thats in the training years
size_t firstTrainingBar(const BarRing& history, int trainFrom) 
{
	size_t barsSeen = history.size();
	size_t first = barsSeen;
	
	//Goes back a day at a time while its still remembered
	while (first > 0 && (first - 1) + history.capacity() > barsSeen && history.date(first - 1) >= trainFrom) 
	{
		first -= 1;
	}
	return first;
}

//tests a pair on its training days only
void Study::screenTraining(const BarRing& history, size_t firstTrainBar, size_t trainBars, ScreenRow& row) {
	trainA.resize(trainBars);
	trainB.resize(trainBars);

	for (size_t count = 0; count < trainBars; count++) { //oldest 1st
		trainA[count] = history.lnA(firstTrainBar + count);
		trainB[count] = history.lnB(firstTrainBar + count);
	}
	try {
		row.screen = screenPair(trainA.data(), trainB.data(), trainBars, config.selectMinHalfLife, config.selectMaxHalfLife, scratch);
		if (!(row.screen.johansen.trace0 >= config.selectMargin * row.screen.johansen.criticalValue)) { //has to beat the critical value by a certain amount
			
			//written w/!-> NaN fails too
			row.screen.passed = false;
		}
		
	}
	catch (const std::runtime_error&) {
		//prices are nearly identical-> this can't be tested
		row.screen = PairScreen();
		result.screenErrors += 1;
	}
}

//adds a pair to the counts + picks it if it passed
void selectAndCount(Slot& slot, ScreenRow& row, WindowRow& windowRow, size_t barsSeen) 
{
	if (slot.control) { //only there to check test works -> never traded
		if (row.enoughHistory) {
			windowRow.controls += 1;

			if (row.screen.johansen.isCointegrated) {
				windowRow.controlsPass += 1;
			}
		}
	}
	else {
		if (barsSeen > 0) { // counts how many pairs got to each step of the test
			windowRow.alive += 1;
		}

		if (barsSeen > 0 && row.member) {
			windowRow.members += 1;
		}
		if (row.member && row.enoughHistory) {
			windowRow.eligible += 1;
			slot.everEligible = true;
			if (row.screen.johansen.isCointegrated) {
				windowRow.johansenPass += 1;
			}
			if (row.screen.passed) 
			{
				windowRow.selected += 1;
				row.selected = true;
				slot.everSelected = true;
			}
		}
	}
}
	

//pair failed test-> cancels any order thats waiting
void Study::withdrawPending(Slot& slot, int pairIndex) {
	PairEngine& engine = *slot.engine;
	for (int arm = 0; arm < ARM_COUNT; arm++) { //every arm e.g K, S
		if (slot.runOfArm[arm] >= 0 && engine.cancelPendingEntry(slot.runOfArm[arm])) {
			Book& book = books[arm];
			size_t slotIndex = (size_t)pairIndex;
			if (book.pendingActive[slotIndex]) {
				releasePending(book, slot, slotIndex);
				result.arm[arm].withdrawn += 1;
			}
			
		}
	}
	
}


//turns a static arm on / off for a new window 
void Study::switchStaticArm(Slot& slot, int arm, int& signal, const OlsFit& ols, double fixedSd, bool selected, bool wasSelected) {
	PairEngine& engine = *slot.engine;
	size_t zWindow = config.base.zWindow;
	if (selected) {
		//gets a new hedge for this window
		if (signal < 0) { //1st time
			signal = engine.addStaticSignal(ols.alpha, ols.beta, zWindow, fixedSd);
			addRun(slot, arm, signal);
		} 
		else 
		{
			engine.restartStaticSignal(signal, ols.alpha, ols.beta, zWindow, fixedSd);
		}
		
		if (!wasSelected) { // its been off-> no point waiting on an old spread 
			engine.clearCoolOff(slot.runOfArm[arm]);
		} 
		
		engine.setRunEnabled(slot.runOfArm[arm], true);
	}
	else if (slot.runOfArm[arm] >= 0) { //didn't pass -> turn it off
		//current trade can still finish
		engine.setRunEnabled(slot.runOfArm[arm], false);
		engine.stopSignal(signal);
	}
	
}

//turns every arm on  / off for a new window
void Study::switchArms(Slot& slot, const OlsFit& ols, bool selected, bool wasSelected) 
{
	PairEngine& engine = *slot.engine;
	if (slot.runOfArm[ARM_KALMAN] >= 0) 
	{
		engine.setRunEnabled(slot.runOfArm[ARM_KALMAN], selected);
	}

	if (slot.runOfArm[ARM_ROLLING_OLS] >= 0) 
	{
		engine.setRunEnabled(slot.runOfArm[ARM_ROLLING_OLS], selected);
	}
	
	if (slot.runOfArm[ARM_KALMAN_STATIC_LEGS] >= 0) {
		//this arm uses z from Kalman but a hedge from OLS
		if (selected) {
			engine.setRunLegBeta(slot.runOfArm[ARM_KALMAN_STATIC_LEGS], true, ols.beta);
		}
		
		engine.setRunEnabled(slot.runOfArm[ARM_KALMAN_STATIC_LEGS], selected);
	}
	if (config.arms[ARM_STATIC])
	{
		switchStaticArm(slot, ARM_STATIC, slot.staticSignal, ols, 0.0, selected, wasSelected);
	}
	if (config.arms[ARM_STATIC_TRAIN_Z]) {
		bool selectedZ = selected && ols.residualSd > 0.0; //can't divide by 0
		switchStaticArm(slot, ARM_STATIC_TRAIN_Z, slot.staticZSignal, ols, ols.residualSd, selectedZ, wasSelected);
	}
}

//starts new window for a pair -> tests it again
void Study::startWindow(Slot& slot, int pairIndex, int window) {
	slot.window = window;
	const PairEngine& engine = *slot.engine;
	const BarRing& history = engine.history();
	int trainFrom = windowStarts[(size_t)window] - config.trainYears * 10000;
	size_t barsSeen = history.size();
	size_t firstTrainBar = firstTrainingBar(history, trainFrom);
	size_t trainBars = barsSeen - firstTrainBar; //today isn't in yet
	
	ScreenRow row;
	row.pair = pairIndex;
	row.window = window;
	row.bars = trainBars;
	
	
	//Both have to be in index b4 window starts
	row.member = slot.control || !config.pointInTime || slot.memberFrom < windowStarts[(size_t)window];
	row.enoughHistory = trainBars >= config.minTrainBars;
	
	WindowRow& windowRow = result.windows[(size_t)window];
	if (row.member && row.enoughHistory) {
		screenTraining(history, firstTrainBar, trainBars, row);
	}
	selectAndCount(slot, row, windowRow, barsSeen);
	screenRows.push_back(row);
	
	bool selected = row.selected;
	bool wasSelected = slot.selected;
	slot.selected = selected;
	if (!selected) {
		withdrawPending(slot, pairIndex);
	}
	switchArms(slot, row.screen.ols, selected, wasSelected);
}

/**
 * Trades
 */

//an order went through-> starts a trade
void Study::openPosition(Slot& slot, int pairIndex, int arm, const Ticket& fill, double unitNotionalA, double unitNotionalB) {
	size_t slotIndex = (size_t)pairIndex;
	Book& book = books[arm];
	Position& position = book.positions[slotIndex];
	position = Position(); //clear last trade

	position.open = true;
	position.scale = book.pendingScale[slotIndex];
	position.reservedGross = book.pendingGross[slotIndex];
	position.reservedA = book.pendingA[slotIndex];
	position.reservedB = book.pendingB[slotIndex];
	position.entryBar = fill.fillBar;
	position.unitSharesA = std::abs(fill.sharesA);
	position.unitSharesB = std::abs(fill.sharesB);
	
	book.pendingActive[slotIndex] = 0;
	book.openNotional += position.scale * (unitNotionalA + unitNotionalB);
	position.cost = config.costPerExecution * position.scale * (unitNotionalA + unitNotionalB); //cost  of buying both
	book.dayCost += position.cost;
	
	if (fill.direction > 0) { //long A->B's  short 1
		position.shortNotional = position.scale * unitNotionalB;
	}
	else 
	{
		position.shortNotional = position.scale * unitNotionalA;
	}
	position.trade.id = (int)result.arm[arm].approvedFills; // 0, 1, 2 etc
	result.arm[arm].approvedFills += 1;
	position.trade.pair = pairIndex;
	
	//window it was decided in
	position.trade.window = book.pendingWindow[slotIndex];
	position.trade.signalDate = slot.data.date[fill.signalBar];
	position.trade.entryDate = slot.data.date[fill.fillBar];
	position.trade.direction = fill.direction;
	position.trade.zEntry = fill.z;
	position.trade.beta = fill.beta;
	position.trade.sigma = fill.sigma;
	position.trade.scale = position.scale;
	position.trade.gross = position.scale * (unitNotionalA + unitNotionalB);
	book.openCount += 1;
	slot.openPositions += 1;
	
}

//saves how a trade ended + takes off cost
void Study::recordExit(const Slot& slot, Book& book, Position& position, const Ticket& fill, double unitNotionalA, double unitNotionalB) const
{
	double cost = config.costPerExecution * position.scale * (unitNotionalA + unitNotionalB); //cost of selling both
	position.cost += cost;
	book.dayCost += cost;
	position.trade.exitDate = slot.data.date[fill.fillBar];
	position.trade.zExit = fill.z;
	
	position.trade.reason = fill.reason;
	position.trade.holdingDays = (int)(fill.fillBar - position.entryBar);
	
}

//pays to borrow short share for a day
void Study::accrueBorrow(Book& book, Position& position) const {
	double borrowFee = config.borrowPerYear / 252.0 * position.shortNotional; //252 trading  days in a year 
	
	position.borrow += borrowFee;
	book.dayBorrow += borrowFee;
}


//adds today's profit on to the total
void Study::recordMark(int arm, int date, double pnl, Book& book, Position& position) {
	book.dayPnl += pnl;
	position.grossPnl += pnl;
	TradeDay tradeDay;
	tradeDay.id = position.trade.id;
	tradeDay.date = date;
	tradeDay.pnl = pnl;
	result.arm[arm].tradeDays.push_back(tradeDay);
	
}

	
//a trade's finished-> gives back its share of limits
void Study::releasePosition(int arm, Book& book, Slot& slot, Position& position) {
	result.arm[arm].trades.push_back(position.trade);
	book.reservedGross -= position.reservedGross;
	book.tickerGross[(size_t)slot.tickerA] -= position.reservedA;
	book.tickerGross[(size_t)slot.tickerB] -= position.reservedB;
	book.openNotional -= position.trade.gross;
	book.openCount -= 1;
	slot.openPositions -= 1;
	position.open = false;
}

//sends every new order to be checked
void Study::queueCandidates(const Slot& slot, int pairIndex) {
	const PairEngine& engine = *slot.engine;
	
	for (size_t count = 0; count < engine.candidateCount(); count++)
	{
		const Ticket& ticket = engine.candidate(count);
		Candidate candidate;
		candidate.pair = pairIndex;
		candidate.index = count;
		candidate.absZ = std::abs(ticket.z);
		candidate.label = slot.spec.label;
		books[slot.armOfRun[(size_t)ticket.run]].candidates.push_back(candidate);
	}
}


//updates each trade w/what engine did today
void Study::applyFills(Slot& slot, int pairIndex, int date, bool marksToo) {
	const PairEngine& engine = *slot.engine;
	const std::vector<Ticket>& fills = engine.fillsThisBar();
	size_t slotIndex = (size_t)pairIndex;
	
	if (slot.fillsHandled == fills.size() && slot.openPositions == 0) { //nothing happened today (this is most days)
		if (marksToo) {
			queueCandidates(slot, pairIndex);
		}
		return;
	}
	
	double markScale[ARM_COUNT];
	bool closing[ARM_COUNT];
	bool opened[ARM_COUNT];
	
	for (int arm = 0; arm < ARM_COUNT; arm++) 
	{ 
		if (slot.runOfArm[arm] >= 0 && books[arm].positions[slotIndex].open)
		{
			markScale[arm] = books[arm].positions[slotIndex].scale;
		}
		else 
		{
			markScale[arm] = 0.0;
		}
		closing[arm] = false;
		opened[arm] = false;
	} 
	
	while (slot.fillsHandled < fills.size()) { //carries on from last time
		const Ticket& fill = fills[slot.fillsHandled];
		int arm = slot.armOfRun[(size_t)fill.run];
		Book& book = books[arm];
		Position& position = book.positions[slotIndex];
		double unitNotionalA = std::abs(fill.sharesA) * fill.fillPriceA;
		double unitNotionalB = std::abs(fill.sharesB) * fill.fillPriceB;
		
		if (fill.action == OrderAction::Open && book.pendingActive[slotIndex]) { //Ignored if this book doesnt have that trade anymore
			openPosition(slot, pairIndex, arm, fill, unitNotionalA,unitNotionalB);
			markScale[arm] = position.scale;
			opened[arm] = true;
		}
		else if (fill.action == OrderAction::Close && position.open) { //sold
			recordExit(slot, book, position, fill, unitNotionalA, unitNotionalB);
			closing[arm] = true;
		}
		slot.fillsHandled += 1;
	}
	if (!marksToo) {
		for (int arm = 0; arm < ARM_COUNT; arm++) { //bought at today's close -> has to pay for tonight too
			if (opened[arm]) {
				accrueBorrow(books[arm], books[arm].positions[slotIndex]);
			}
		} 
		return;
	}
	
	for (int arm = 0; arm < ARM_COUNT; arm++) 
	{
		if (slot.runOfArm[arm] >= 0) 
		{
			Book& book = books[arm];
			Position& position = book.positions[slotIndex];
			double mark = engine.markThisBar(slot.runOfArm[arm]);
			
			if (mark != 0.0 && markScale[arm] != 0.0) {
				double pnl = markScale[arm] * mark;
				recordMark(arm, date, pnl, book, position);
			}
			if (closing[arm]) { //sold today -> nothing to pay
				copyTotalsToTrade(position);
				releasePosition(arm, book, slot, position);
			}
			else if (position.open) { // still open->pay for tonight
				accrueBorrow(book,position);
			}
			
		}
	}
	queueCandidates(slot, pairIndex);
	
} 

//no prices for ages-> close trade at the last 1
void Study::strand(Slot& slot, int pairIndex, int date) {
	size_t slotIndex = (size_t)pairIndex;
	size_t lastBar = slot.nextBar - 1;
	
	for (int arm = 0; arm < ARM_COUNT; arm++)
	{
		if (slot.runOfArm[arm] >= 0) {
			Book& book = books[arm];
			Position& position = book.positions[slotIndex];
			
			if (position.open) {
				double exitNotional = position.scale * (position.unitSharesA * slot.data.closeA[lastBar] +position.unitSharesB * slot.data.closeB[lastBar]);
				double cost = config.costPerExecution * exitNotional;
				position.cost += cost;
				book.dayCost += cost;
				position.trade.exitDate = date;
				position.trade.reason = ExitReason::End;
				position.trade.holdingDays = (int)(lastBar - position.entryBar);
				copyTotalsToTrade(position);
				releasePosition(arm, book, slot, position);
				result.arm[arm].stranded += 1;
			}
			
			if (book.pendingActive[slotIndex]) { // never going to go through
				releasePending(book, slot, slotIndex);
			}
			
			//forget it -> it doesn't carry on w/out us
			slot.engine->flattenRun(slot.runOfArm[arm]);
		}
		
	}
}

//true if 1st order should be looked at b4 the 2nd
bool goesFirst(const Candidate& first, const Candidate& second) {
	if (first.absZ != second.absZ) {
		return (first.absZ > second.absZ);
	}
	
	return (first.label < second.label);
	
}


/**
 * Limits
 */

//sorts orders -> biggest z goes 1st 
void Study::sortCandidates(Book& book) const {
	std::sort(book.candidates.begin(), book.candidates.end(), goesFirst);
}

//picks size of an order + checks it against the limits
OrderSize Study::sizeOrder(const Book& book, const Slot& slot, const Ticket& ticket, double unitNotionalA, double unitNotionalB, ArmResult& armResult) const {
	double capital = config.capital;
	
	//a spread that moves less-> gets a bigger trade
	double scale = 0.0;
	bool approved = true;
	
	if (config.equalRisk) {
		if (ticket.sigma > 0.0) 
		{
			scale = config.riskPerTrade * capital / (unitNotionalA * ticket.sigma);
		}
		else { //can't pick a size
			approved = false;
			armResult.refusedNoRisk += 1;
		}
		
	}
	else { //Same size every time
		scale = config.grossPerTrade * capital / (unitNotionalA + unitNotionalB);
	}
	double gross = scale * (unitNotionalA + unitNotionalB);
	bool shrunk = false;
	
	if (approved && config.caps) {
		if (gross > config.maxTradeGross * capital) { //too big-> make it smaller
			scale *= config.maxTradeGross * capital / gross;
			gross = config.maxTradeGross * capital;
			shrunk = true;
			
		}
		
		double slack = 1.0 + 1e-9; //Tiny bit extra so exactly on a limit still passes
		if (book.reservedGross + gross > config.maxBookGross * capital * slack) {
			approved = false; //no  room left
			armResult.refusedBookCap += 1;
		}
		else if (book.tickerGross[(size_t)slot.tickerA] + scale * unitNotionalA > config.maxTickerGross * capital * slack || book.tickerGross[(size_t)slot.tickerB] + scale * unitNotionalB > config.maxTickerGross * capital * slack) {
			approved = false;
			armResult.refusedTickerCap += 1; //too much in 1 share
		}
		
	}
	return {scale, gross, approved, shrunk};
}
	
//saves order until it goes through + takes from limits now
void reserveOrder(Book& book, const Slot& slot, size_t pairIndex, double scale, double gross, double unitNotionalA, double unitNotionalB) {
	book.reservedGross += gross;
	book.tickerGross[(size_t)slot.tickerA] += scale * unitNotionalA;
	book.tickerGross[(size_t)slot.tickerB] += scale * unitNotionalB;
	book.pendingScale[pairIndex] = scale;
	book.pendingGross[pairIndex] = gross;
	
	
	//give back same amount later
	book.pendingA[pairIndex] = scale * unitNotionalA;
	book.pendingB[pairIndex] = scale * unitNotionalB;
	book.pendingWindow[pairIndex] = slot.window;
	book.pendingActive[pairIndex] = 1;
} 
	
// answers all of today's orders -> yes / no
void Study::decide(int arm, int date) {
	Book& book = books[arm];

	if (book.candidates.empty()) {
		return;
	}
	
	ArmResult& armResult = result.arm[arm];
	sortCandidates(book);
	for (const Candidate& candidate : book.candidates) { // every  order thats waiting
		Slot& slot = slots[(size_t)candidate.pair];
		const Ticket& ticket = slot.engine->candidate(candidate.index);
		size_t pairIndex = (size_t)candidate.pair;
		armResult.orders += 1;
		double unitNotionalA = std::abs(ticket.sharesA) * ticket.refPriceA;
		double unitNotionalB = std::abs(ticket.sharesB) * ticket.refPriceB; 
		
		OrderSize size = sizeOrder(book, slot,ticket, unitNotionalA, unitNotionalB, armResult);

		if (size.approved) {
			reserveOrder(book, slot, pairIndex, size.scale, size.gross, unitNotionalA, unitNotionalB);
			armResult.approved += 1;
			if (size.shrunk)
			{
				armResult.scaledByTradeCap += 1;
			}
		}
		slot.engine->resolve(candidate.index, size.approved);
		if (size.approved && config.fill == FillModel::SameClose) {
			applyFills(slot, candidate.pair, date, false); //Already went through
		}
		
	}
	book.candidates.clear();
}


/**
 * Setting up
 */

//Leaves out any pair that rules were made with
std::vector<PairSpec> withoutExcluded(const std::vector<PairSpec>& listedSpecs, const ResearchConfig& config, ResearchResult& result) {
	std::vector<PairSpec> specs;
	for (const PairSpec& thisSpec : listedSpecs) 
	{
		
		//checks name both ways round e.g v_ma + ma_v
		std::string tickerA = tickerOf(thisSpec.fileA);
		std::string tickerB = tickerOf(thisSpec.fileB);
		bool excluded = false;
		
		for (const std::string& thisName : config.exclude) //checks if its on a list of ones to leave out
		{
			if (thisName == tickerA + "_" + tickerB || thisName == tickerB + "_" + tickerA) 
			{
				excluded = true;
			}
		} 
		if (excluded) {
			result.excluded += 1;
		}
		else 
		{
			specs.push_back(thisSpec);
		}
	}
	return specs;
}

//leaves out any pair that has a bad share in it
std::vector<PairSpec> withoutDropped(const std::vector<PairSpec>& specs, const std::vector<DataFix>& fixes, ResearchResult& result) {
	
	std::vector<PairSpec> kept;
	for (const PairSpec& thisSpec : specs) {
		bool dropped = false;
		
		for (const DataFix& fix : fixes) //checks if a fix says to drop it
		{
			if (fix.action == "drop" && (tickerOf(thisSpec.fileA) == fix.ticker || tickerOf(thisSpec.fileB) == fix.ticker)) {
				dropped = true;
			}
		} 
		if (dropped) {
			result.droppedPairs += 1;
		}
		else {
			
			kept.push_back(thisSpec);
		}
	}
	return kept;
}

//removes every price thats marked as bad
void applyDataFixes(Market& market, const std::vector<PairSpec>& specs, const std::vector<DataFix>& fixes, ResearchResult& result) {
	for (const DataFix& thisFix : fixes) { //Every fix in the file
		if (thisFix.action == "drop") 
		{
			result.fixesApplied.push_back(thisFix.ticker + ": dropped from the universe (" + thisFix.reason + ")");
		}
		else {
			for (const PairSpec& thisSpec : specs)
			{
				for (const std::string& thisFile : {thisSpec.fileA, thisSpec.fileB}) 
				{ 
					if (tickerOf(thisFile) == thisFix.ticker) {
						size_t droppedBars = market.dropBefore(thisFile, thisFix.date);
						if (droppedBars > 0) { //0 if its already been done
							result.fixesApplied.push_back(thisFix.ticker + ": history starts " + dateToString(thisFix.date) + ", " + std::to_string(droppedBars) + " earlier bars dropped (" + thisFix.reason + ")");
						}
					}
				}
			}
		}
	}
	
}

// saves the S&P 500 prices for later 
void copyMarketSeries(const Market& market, const std::vector<PairSpec>& specs, ResearchResult& result) {
	for (const PairSpec& spec : specs) 
	{
		for (const std::string& file : {spec.fileA, spec.fileB}) 
		{
			if (tickerOf(file) == "spy" && result.marketDates.empty()) { //only need it once
				const Series& spy = market.series(file);
				result.marketDates = spy.date;
				result.marketCloses = spy.close;
				
			}
		}
		
		
	}
}


//works out the date that each window starts + ends
void Study::buildWindows() { 
	if (config.windowMonths != 12 && config.windowMonths != 6) {
		throw std::runtime_error("window length must be 6 or 12 months");
	}
	
	for (int year = config.firstTestYear; year <= config.lastTestYear; year++) { //every test year
		windowStarts.push_back(year * 10000 + 101); //1 Jan
		
		if (config.windowMonths == 6) { // 1 July
			windowStarts.push_back(year * 10000 + 701);
		}
		
	}
	endSentinel = (config.lastTestYear + 1) * 10000 + 101;
	result.windows.resize(windowStarts.size());
	
	for (size_t window = 0; window < windowStarts.size(); window++) 
	{
		result.windows[window].from = windowStarts[window];
		if (window + 1 < windowStarts.size()) { //ends the day thats just b4 the next window
			
			result.windows[window].until = dayBefore(windowStarts[window + 1]);
		}
		else {
			result.windows[window].until = dayBefore(endSentinel);
		}
	}

}

//makes settings that're used for every engine
EngineConfig Study::buildEngineConfig() const {
	EngineConfig engineConfig;
	engineConfig.gates = config.base.gates;
	engineConfig.fill = config.fill;
	engineConfig.rebase = config.rebase;
	engineConfig.forceCloseAtEnd = false;
	engineConfig.legacyNanSkip = false;
	
	//Not needed as its done here
	engineConfig.keepDaily = false;


	//262 weekdays in a year at most + a few spare
	engineConfig.historyBars = (size_t)config.trainYears * 262 + 16;
	return engineConfig;
}

//gives each file a number of its own
int Study::tickerId(const std::string& file) {
	if (tickerIds.count(file) > 0) { //already has 1
		return tickerIds[file];
	}
	int id = (int)tickerIds.size();
	tickerIds[file] = id;
	return id;
}

//sets up a pair -> its prices + when it joined the index
void Study::buildSlot(Slot& slot, const PairSpec& spec, const Market& market, const std::unordered_map<std::string, Member>& members) {
	slot.spec = spec;
	std::string fileA = spec.fileA;
	std::string fileB = spec.fileB;
	if (config.swapLegs) {
		fileA = spec.fileB;
		fileB = spec.fileA;
	} 
	const Series& seriesA = market.series(fileA);
	const Series& seriesB = market.series(fileB);
	alignPair(seriesA, seriesB, slot.data);
	slot.control = spec.group.rfind("ctl_", 0) == 0; // starts w/ctl_
	slot.tickerA = tickerId(seriesA.file);
	slot.tickerB = tickerId(seriesB.file);
	if (!slot.control) {
		std::string nameA = tickerOf(seriesA.file);
		std::string nameB = tickerOf(seriesB.file);
		
		if (members.count(nameA) == 0 || members.count(nameB) == 0) {
			throw std::runtime_error("pair " + spec.label + " has a ticker with no index-entry date in " + config.membersFile);
		}
		Member memberA = members.at(nameA);
		Member memberB = members.at(nameB);
		
		//needs both so use later date
		slot.memberFrom = std::max(memberA.dateAdded, memberB.dateAdded);
		slot.financial = memberA.financial || memberB.financial;
		result.pairs += 1;
	}
	else {
		result.controls += 1;
		
	}
	result.labels.push_back(spec.label);
	result.groups.push_back(spec.group);
}

void Study::buildEngine(Slot& slot, const EngineConfig& engineConfig) { // sets up an engine for a pair
	slot.engine = std::make_unique<PairEngine>(engineConfig);
	

	if (!slot.control) {
		
		//must see every day so are added now -> static ones added later
		if (config.arms[ARM_KALMAN] || config.arms[ARM_KALMAN_STATIC_LEGS]) { //both use same signal
			int kalmanSignal = slot.engine->addKalmanSignal(config.base.kalman, config.base.zWindow);
			
			if (config.arms[ARM_KALMAN]) {
				addRun(slot, ARM_KALMAN, kalmanSignal);
			}

			if (config.arms[ARM_KALMAN_STATIC_LEGS]) {
				addRun(slot, ARM_KALMAN_STATIC_LEGS, kalmanSignal);
			}
			
		}
		if (config.arms[ARM_ROLLING_OLS]) {
			int rollingSignal = slot.engine->addRollingOlsSignal(config.rollingOlsWindow, config.base.zWindow);

			
			addRun(slot, ARM_ROLLING_OLS, rollingSignal);
		}
	}

}

//sets up every pair + returns list of all trading days
std::vector<int> Study::buildSlots(const std::vector<PairSpec>& specs, const Market& market, const std::unordered_map<std::string, Member>& members) 
{
	EngineConfig engineConfig = buildEngineConfig();
	std::vector<int> calendar;
	slots.resize(specs.size());
	clocks.resize(specs.size());

	for (size_t count = 0; count < specs.size(); count++) { //every pair in the list
		Slot& slot = slots[count];
		buildSlot(slot, specs[count], market, members);
		buildEngine(slot, engineConfig);
		if (slot.data.n) {

			clocks[count].nextDate = slot.data.date[0];
			mergeCalendar(calendar, slot.data.date, slot.data.n);
		}
	}
	
	return calendar;
}

//starts every total in every book at 0
void Study::sizeBooks() {
	for (int arm = 0; arm < ARM_COUNT; arm++)
	{
		Book& book = books[arm];
		book.positions.resize(slots.size());
		book.pendingScale.assign(slots.size(), 0.0);
		book.pendingGross.assign(slots.size(), 0.0);
		book.pendingA.assign(slots.size(), 0.0);
		book.pendingB.assign(slots.size(), 0.0);
		book.pendingWindow.assign(slots.size(), 0);
		book.pendingActive.assign(slots.size(), 0);
		book.tickerGross.assign(tickerIds.size(), 0.0);
	}
}

	
/**
 * Each day
 */

//gives every pair that has a price today to its engine
void Study::feedBars(int date) {
	int windowCount = (int)windowStarts.size();
	
	for (size_t count = 0; count < slots.size(); count++)
	{
		if (clocks[count].nextDate == date) { //has a price today
			
			Slot& slot = slots[count];

			//checks for a new window w/o using today's price
			int window = slot.window;
			
			while (window + 1 < windowCount && date >= windowStarts[(size_t)window + 1]) 
			{
				window += 1;
			}

			if (window != slot.window) {
				startWindow(slot, (int)count, window);
			}
			if (!slot.ended && date >= endSentinel) { //all windows done -> no new trades
				for (int arm = 0; arm < ARM_COUNT; arm++) {
					if (slot.runOfArm[arm] >= 0) {
						slot.engine->setRunEnabled(slot.runOfArm[arm], false);
					}

				}
				
				slot.ended = true;
			}
			
			//does everything for this day except new orders
			slot.engine->onBar(barAt(slot.data, slot.nextBar));
			slot.nextBar += 1;
			clocks[count].lastDate = date;
			
			if (slot.nextBar < slot.data.n) {
				
				clocks[count].nextDate = slot.data.date[slot.nextBar];
			}
			else //no days left
			{
				clocks[count].nextDate = -1;
			}
			slot.fillsHandled = 0;
			result.pairBars += 1;
			applyFills(slot, (int)count, date, true);
		}

	}
}


//closes trades if theres been no price for ages 
void Study::strandQuietPairs(int date) {
	for (size_t count = 0; count < slots.size(); count++) 
	{
		BarClock& clock = clocks[count];

		if (clock.lastDate == date) {
			clock.sessionsWithoutBar = 0;
		}
		else if (clock.lastDate >= 0) { //Has started 
			clock.sessionsWithoutBar += 1;
			if (clock.sessionsWithoutBar == config.strandAfterSessions) {  //only do it once
				strand(slots[count], (int)count, date);
				
			}
		}
	}
	
}


//saves today's totals then sets them back to 0
void Study::closeDay(int date) 
{
	for (int arm = 0; arm < ARM_COUNT; arm++)
	{
		if (config.arms[arm])
		{
			Book& book = books[arm];
			DailyRow row;

			row.date = date;
			row.cost = book.dayCost;
			row.borrow = book.dayBorrow;
			row.pnl = book.dayPnl - book.dayCost - book.dayBorrow;
			row.gross = book.openNotional;
			row.openCount = book.openCount;
			row.reserved = book.reservedGross;
			result.arm[arm].daily.push_back(row);
			book.dayPnl = 0.0;
			book.dayCost = 0.0;
			book.dayBorrow = 0.0;
		}

	}
	
}

//does a full day-> prices, orders, then saves totals
void Study::runDay(int date) {
	feedBars(date);
	for (int arm = 0; arm < ARM_COUNT; arm++)
	{
		if (config.arms[arm]) {
			decide(arm, date);
		}
	}
	
	strandQuietPairs(date);
	closeDay(date);
	
	if (result.firstTestDate == 0 && date >= windowStarts.front()) 
	{
		result.firstTestDate = date;
	}

}

//adds up trades + checks it matches the daily profit
void Study::wrapUpArm(int arm)
{
	ArmResult& armResult = result.arm[arm];
	double tradeSum = 0;
	for (const PortfolioTrade& trade : armResult.trades) {
		tradeSum += trade.netPnl;
	}
	
	for (size_t count = 0; count < slots.size(); count++) { //Every trade thats still open
		Position& position = books[arm].positions[count];
		if (position.open) {
			copyTotalsToTrade(position);
			
			//this 1's still open -> count days up to now
			position.trade.holdingDays = (int)(slots[count].data.n - 1 - position.entryBar);
			tradeSum += position.trade.netPnl;
			armResult.trades.push_back(position.trade);
		}
	}
	
	double dailySum = 0;
	for (const DailyRow& row : armResult.daily) 
	{
		dailySum += row.pnl;
	}
	armResult.reconcile = dailySum -tradeSum; // should be  0
	
	for (const Slot& thisSlot : slots) 
	{
		if (thisSlot.runOfArm[arm] >= 0) {
			armResult.betaRefusals += thisSlot.engine->betaRefusals(thisSlot.runOfArm[arm]);
		}

	}
	
}

//finishes off every arm + counts up pairs
void Study::wrapUp() {
	for (int arm = 0; arm < ARM_COUNT; arm++) 
	{
		if (config.arms[arm]) {
			wrapUpArm(arm);
		}
	}
	for (const Slot& slot : slots) 
	{
		if (slot.everEligible) 
		{
			result.distinctEligible += 1;
		}
		if (slot.everSelected) {
			result.distinctSelected += 1;
		}
		result.closeFallbackFills += slot.engine->closeFallbackFills;
	}
}


/**
 * Saving + running
 */

//Opens a file to write to -> gives an error if it can't
std::ofstream openCsv(const std::string& path) 
{
	std::ofstream file(path);
	if (!file)
	{
		throw std::runtime_error("couldnt write " + path);
	} 
	return file;
}


// Saves result of every test to a CSV
void Study::writeScreenCsv() const {
	if (!config.outPrefix.empty())
	{
		std::ofstream screenFile = openCsv(config.outPrefix + "_screen.csv");
		screenFile << "pair,group,windowFrom,trainBars,member,enoughHistory,trace,critical,cointegrated,halfLife,alpha,beta,residSd,selected\n";
		screenFile << std::setprecision(10);
		for (const ScreenRow& row : screenRows) //a row for each test
		{
			bool tested = row.member && row.enoughHistory;
			screenFile << result.labels[(size_t)row.pair] << "," << result.groups[(size_t)row.pair] << ",";
			screenFile << dateToString(windowStarts[(size_t)row.window]) << "," << row.bars << ",";

			screenFile << (int)row.member << "," << (int)row.enoughHistory << ",";
			if (tested) 
			{
				screenFile << row.screen.johansen.trace0 << "," << row.screen.johansen.criticalValue << ",";
				screenFile << (int)row.screen.johansen.isCointegrated << "," << row.screen.residualOU.halfLife;
				screenFile << "," << row.screen.ols.alpha << "," << row.screen.ols.beta << ",";
				screenFile << row.screen.ols.residualSd;
			}
			else 
			{
				screenFile << ",,,,,,"; // leave 7 blank

			}

			screenFile << "," << (int)row.selected << "\n";
		}

	}
}
}


ResearchResult runResearch(const ResearchConfig& config)
{
	ResearchResult result;
	Study study(config, result);
	
	//1 -> gets the list of pairs
	std::vector<PairSpec> listedSpecs = readPairList(config.pairList);
	std::unordered_map<std::string, Member> members = readMembers(config.membersFile);
	std::vector<PairSpec> allowed = withoutExcluded(listedSpecs, config, result);
	//2 -> loads + fixes any bad prices
	std::vector<DataFix> fixes = readDataFixes(config.dataFixesFile);
	std::vector<PairSpec> specs = withoutDropped(allowed, fixes, result);
	Market market;
	market.load(specs, config.dataEnd, config.threads);
	applyDataFixes(market, specs, fixes, result);
	copyMarketSeries(market, specs, result);
	
	std::chrono::steady_clock::time_point startTime = std::chrono::steady_clock::now();
	
	study.buildWindows();
	
	//3-> sets up every pair w/an engine
	std::vector<int> calendar = study.buildSlots(specs, market, members);
	
	
	study.sizeBooks();
	if (calendar.empty()) {
		throw std::runtime_error("no price data for any pair in " + config.pairList);
	}
	result.firstDate = calendar.front();
	result.lastDate = calendar.back();
	
	
	//4-> goes through every day in order
	for (int date : calendar) 
	{

		study.runDay(date);
	}
	
	//5-> finishes off + saves time that it took
	study.wrapUp();
	result.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - startTime).count();
	
	study.writeScreenCsv();
	return result;
}


//Turns 2 dates into years e.g "2008-2015"
static std::string years(int from, int until) {
	return std::to_string(from / 10000) + "-" + std::to_string(until / 10000);
} 

//splits results up into a few date ranges
std::vector<ReportPeriod> reportPeriods(const ResearchConfig& config, const ResearchResult& result) 
{
	std::vector<ReportPeriod> periods;
	int first = result.firstTestDate;
	int last = result.lastDate;
	bool holdout = last > HOLDOUT_LAST_DEV_DATE; //hidden years were used
	int developmentEnd = last;
	if (holdout) 
	{
		developmentEnd = HOLDOUT_LAST_DEV_DATE;
	}
	
	//this isnt used if designUntil is 0
	int afterDesign = dayAfter(config.designUntil);
	int afterDevelopment = dayAfter(HOLDOUT_LAST_DEV_DATE);
	
	if (config.designUntil == 0 || config.designUntil >= last) { //no design years
		periods.push_back({"development", "development " + years(first, developmentEnd), first, developmentEnd});
	} else {
		//picked using these years so they dont count as a real test
		periods.push_back({"design", "design windows " + years(first, config.designUntil), first, config.designUntil});
		
		periods.push_back({"validation", "validation " + years(afterDesign, developmentEnd), afterDesign, developmentEnd});
	}
	if (holdout) {
		periods.push_back({"holdout", "HOLD-OUT " + years(afterDevelopment, last), afterDevelopment, last});
		
		if (config.designUntil != 0 && config.designUntil < last) 
		{
			periods.push_back({"oos", "out of sample " + years(afterDesign, last), afterDesign, last});
		}
		
		periods.push_back({"full", "full record " + years(first, last), first, last});
	}
	return periods;

	
}
namespace {

const int FULL_PRECISION = 17; //enough digits that nothing's lost

//saves a row for every day
void writeDailyCsv(const ResearchConfig& config, const ResearchResult& result) {
	std::ofstream daily = openCsv(config.outPrefix + "_daily.csv");
	daily << "arm,date,pnl,cost,borrow,gross,open,reserved\n" << std::setprecision(FULL_PRECISION);

	for (int arm = 0; arm < ARM_COUNT; arm++) 
	{
		for (const DailyRow& thisRow : result.arm[arm].daily) 
		{
			if (thisRow.date >= result.firstTestDate) {//no trades b4 this
				daily << armName(arm) << "," << dateToString(thisRow.date) << "," << thisRow.pnl << "," << thisRow.cost << ",";
				daily << thisRow.borrow << "," << thisRow.gross << "," << thisRow.openCount << "," << thisRow.reserved << "\n";
			}
		}
	}
}

//saves a row for every trade
void writeTradesCsv(const ResearchConfig& config, const ResearchResult& result) {
	std::ofstream trades = openCsv(config.outPrefix + "_trades.csv");
	trades << "arm,id,pair,group,window,signalDate,entryDate,exitDate,direction,zEntry,zExit,beta,sigma,scale,gross,grossPnl,cost,borrow,netPnl,holdingDays,exitReason\n";
	trades << std::setprecision(FULL_PRECISION);
	for (int arm = 0; arm < ARM_COUNT; arm++) 
	{
		for (const PortfolioTrade& trade : result.arm[arm].trades) 
		{
			std::string exitReason = "open";
			if (trade.exitDate != 0) {
				exitReason = exitReasonName(trade.reason);
			}
			
			trades << armName(arm) << "," << trade.id << "," << result.labels[(size_t)trade.pair] << ",";
			trades << result.groups[(size_t)trade.pair] << ",";
			trades << dateToString(result.windows[(size_t)trade.window].from) << "," << dateToString(trade.signalDate);
			
			trades << "," << dateToString(trade.entryDate) << "," << dateToString(trade.exitDate) << ",";
			trades << trade.direction << "," << trade.zEntry << "," << trade.zExit << "," << trade.beta << ",";

			trades << trade.sigma << "," << trade.scale << "," << trade.gross << "," << trade.grossPnl << ",";

			trades << trade.cost << "," << trade.borrow << "," << trade.netPnl << "," << trade.holdingDays << ",";
			trades << exitReason << "\n";
		}
	}
	
}

//saves a row for every window
void writeWindowsCsv(const ResearchConfig& config, const ResearchResult& result) {
	std::ofstream windows = openCsv(config.outPrefix + "_windows.csv");
	
	windows << "from,until,alive,members,eligible,johansenPass,selected,controls,controlsPass";
	
	for (int arm = 0; arm < ARM_COUNT; arm++) 
	{
		if (config.arms[arm]) {
			windows << "," << armName(arm) << "_pnl," << armName(arm) << "_entries";
		}
	}
	windows << "\n" << std::setprecision(FULL_PRECISION);
	for (size_t window = 0; window < result.windows.size(); window++) { //every window e.g 2008, 2009
		const WindowRow& windowRow = result.windows[window];
		windows << dateToString(windowRow.from) << "," << dateToString(windowRow.until) << "," << windowRow.alive << ",";
		windows << windowRow.members << "," << windowRow.eligible << "," << windowRow.johansenPass << ",";
		windows << windowRow.selected << "," << windowRow.controls << "," << windowRow.controlsPass;
		
		for (int arm = 0; arm < ARM_COUNT; arm++)
		{
			if (config.arms[arm])
			{
				double pnl = 0;
				for (const DailyRow& thisRow : result.arm[arm].daily) 
				{ 
					
					if (thisRow.date >= windowRow.from && thisRow.date <= windowRow.until)
					{
						pnl += thisRow.pnl;
					}
				}
				
				size_t entries = 0;
				
				for (const PortfolioTrade& thisTrade : result.arm[arm].trades)
				{
					if (thisTrade.window == (int)window) {
						entries += 1;
					}
				}
				
				windows << "," << pnl << "," << entries;
			}
			
		}
		windows << "\n";

	}
}

//Saves profit of each trade on each day
void writeTradePnlCsv(const ResearchConfig& config, const ResearchResult& result) {
	std::ofstream tradeDays = openCsv(config.outPrefix + "_tradepnl.csv");
	
	tradeDays << "arm,id,date,pnl\n" << std::setprecision(FULL_PRECISION);
	
	for (int arm = 0; arm < ARM_COUNT; arm++) 
	{
		for (const TradeDay& thisTradeDay : result.arm[arm].tradeDays)
		{
			tradeDays << armName(arm) << "," << thisTradeDay.id << "," << dateToString(thisTradeDay.date) << "," << thisTradeDay.pnl;
			tradeDays << "\n";
		}
	}
	
}

//main results-> Python checks it gets the same
void writeSummaryCsv(const ResearchConfig& config, const ResearchResult& result) {
	std::ofstream summary = openCsv(config.outPrefix + "_summary.csv");
	summary << "arm,period,from,until,days,pnl,annualReturn,annualVol,sharpe,sharpeSE,maxDrawdown,capital\n";
	summary << std::setprecision(FULL_PRECISION);
	for (int arm = 0; arm < ARM_COUNT; arm++) {
		if (config.arms[arm]) {
			for (const ReportPeriod& thisPeriod : reportPeriods(config, result)) { //A row for each date range
				PortfolioMetrics metrics = portfolioMetrics(result.arm[arm].daily, config.capital, thisPeriod.from, thisPeriod.until);
				summary << armName(arm) << "," << thisPeriod.key << "," << dateToString(thisPeriod.from) << ",";
				summary << dateToString(thisPeriod.until) << "," << metrics.days << "," << metrics.pnl << ",";
				summary << metrics.annualReturn << "," << metrics.annualVol << "," << metrics.sharpe << ",";
				summary << metrics.sharpeSE << "," << metrics.maxDrawdown << "," << config.capital << "\n";
			}
		}
		
	}
	
}

void writeMarketCsv(const ResearchConfig& config, const ResearchResult& result)  //saves S&P 500 prices
{
	std::ofstream market = openCsv(config.outPrefix + "_market.csv");
	market << "date,spy\n" << std::setprecision(FULL_PRECISION);
	
	for (size_t index = 0; index < result.marketDates.size(); index++) {
		//1 day extra -> 1st return can be worked out
		if (!(index + 1 < result.marketDates.size() && result.marketDates[index + 1] < result.firstTestDate)) {
			market << dateToString(result.marketDates[index]) << "," << result.marketCloses[index] << "\n";
		}
	}
}


}

//saves every CSV file -> does nothing if there's no name for them
void writeResearch(const ResearchConfig& config, const ResearchResult& result) {
	if (config.outPrefix.empty()) { 
		return;
	}

	writeDailyCsv(config, result);
	writeTradesCsv(config, result);
	writeWindowsCsv(config, result);
	writeTradePnlCsv(config, result);
	writeSummaryCsv(config, result);
	if (!result.marketDates.empty())
	{
		writeMarketCsv(config, result);
	} 
}
namespace {


/**
 * Printing
 */

// prints a line of stats for a date range
void printPeriod(const char* name, const ArmResult& armResult, double capital, int from, int until) {
	PortfolioMetrics metrics = portfolioMetrics(armResult.daily, capital, from, until);
	if (metrics.days == 0) 
	{
		return;
	}
	std::cout << "    " << std::left << std::setw(28) << name << std::right << std::fixed << "Sharpe ";
	std::cout << std::setprecision(2) << std::setw(6) << metrics.sharpe << " (SE " << metrics.sharpeSE << ")";
	std::cout << "   return " << std::setprecision(2) << std::setw(6) << 100.0 * metrics.annualReturn << "%/yr";
	std::cout << "   vol " << std::setw(5) << 100.0 * metrics.annualVol << "%";
	std::cout << "   max drawdown " << std::setw(5) << 100.0 * metrics.maxDrawdown << "%";
	std::cout << "   net $" << std::setprecision(0) << metrics.pnl << "   (" << metrics.days << " days)\n";
	std::cout << std::defaultfloat << std::setprecision(6); //put number format back to normal
}

//true / false-> on / off
std::string onOrOff(bool value) {
	if (value) {
		return "on";
		
	}
	return "off";
}

//prints all of the settings that were used
void printHeader(const ResearchConfig& config, const ResearchResult& result) {
	//check dates not the flag as some files aren't hidden
	bool pastCutoff = result.lastDate > HOLDOUT_LAST_DEV_DATE;
	std::cout << "walk-forward portfolio: " << result.pairs << " candidate pairs (" << result.excluded;
	std::cout << " rule-development pairs left out), " << result.controls << " control pairs\n";
	std::cout << "data " << dateToString(result.firstDate) << " to " << dateToString(result.lastDate);
	if (!pastCutoff) {
		std::cout << "  [hold-out sealed: nothing after 2022-12-31 was read]";
	} 
	else if (holdoutUnsealed()) {
		std::cout << "  [HOLD-OUT UNSEALED]";
	}
	else 
	{ 
		std::cout << "  [files outside the seal: hand-downloaded or synthetic data]";
	}
	
	std::cout << "\n";
	std::cout << "settings: " << config.windowMonths << "-month windows from " << config.firstTestYear << ", ";
	std::cout << config.trainYears << "-year training, fills at the ";
	if (config.fill == FillModel::NextOpen) {
		std::cout << "next open";
		
	}
	else {
		std::cout << "same close";
	}
	
	std::cout << ", cost " << config.costPerExecution * 1e4 << " bp, borrow " << config.borrowPerYear * 1e4 << " bp/yr, ";
	
	if (config.equalRisk) {
		std::cout << "equal-risk sizing";
	}
	else 
	{
		std::cout << "equal-notional sizing";
		
	}
	
	std::cout << ", caps " << onOrOff(config.caps) << ", point-in-time membership " << onOrOff(config.pointInTime);
	std::cout << ", rebase " << config.rebase;
	if (!config.halfLifeGate) 
	{
		std::cout << ", half-life gate OFF";
	}
	
	if (config.swapLegs) 
	{
		std::cout << ", legs SWAPPED";
	}
	std::cout << "\n";
	std::cout << "trade rules: entry " << config.base.trade.entryZ << " < abs(z) < " << config.base.trade.maxEntryZ;
	std::cout << ", stop " << config.base.trade.stopZ << ", z window " << config.base.zWindow << ", kalman Q ";
	std::cout << config.base.kalman.Q << ", selection needs trace >= " << config.selectMargin << " x critical value\n";
	
	for (const std::string& fix : result.fixesApplied) 
	{
		std::cout << "data fix: " << fix << "\n";
	}
	if (result.droppedPairs) {
		std::cout << "data fix: " << result.droppedPairs << " pairs left out with their dropped ticker\n";
	}
}

// prints how many pairs got through each step
void printFunnel(const ResearchResult& result) 
{
	size_t eligible = 0;
	size_t johansen = 0;
	size_t selected = 0;
	size_t controls = 0;
	size_t controlsPass = 0;
	std::vector<size_t> selectedCounts;
	for (const WindowRow& windowRow : result.windows) { //Adds up all the windows
		if (windowRow.from <= result.lastDate) {
			eligible += windowRow.eligible;
			johansen += windowRow.johansenPass;
			selected += windowRow.selected;
			controls += windowRow.controls;
			controlsPass += windowRow.controlsPass;
			selectedCounts.push_back(windowRow.selected);
			
		}
	}
	
	//Sorted so middle 1's the median
	std::sort(selectedCounts.begin(), selectedCounts.end());
	size_t median = 0;
	if (!selectedCounts.empty()) {
		median = selectedCounts[selectedCounts.size() / 2];
	}
	std::cout << "screening (pair-windows): " << eligible << " screened, " << johansen << " cointegrated at 5%, ";
	std::cout << selected << " selected (also half-life in band). median ";
	std::cout << median; 
	std::cout << " pairs selected per window\n";
	std::cout << "distinct pairs: " << result.distinctEligible << " screened at least once, " << result.distinctSelected;
	std::cout << " selected at least once\n";
	std::cout << "controls (same-index funds, share classes): cointegrated in " << controlsPass << " of " << controls;
	std::cout << " pair-windows\n";
	
	if (result.screenErrors) {
		std::cout << "johansen test not computable (series too alike) in " << result.screenErrors << " pair-windows\n";
	}
}
	
//Totals for all of trades in an arm
struct TradeTally 
{
	size_t closed = 0;
	size_t open = 0;
	size_t wins = 0;
	size_t stops = 0;
	size_t timeouts = 0;
	size_t pairs = 0;
	double gross = 0;
	double cost = 0;
	double borrow = 0;
	double holdingDays = 0;
};


//Adds up all of trades in an arm
TradeTally tallyTrades(const ArmResult& armResult) {
	size_t closed = 0;
	size_t open = 0;
	size_t wins = 0;
	size_t stops = 0;
	size_t timeouts = 0;
	double gross = 0;
	double cost = 0;
	double borrow = 0;
	double holdingDays = 0;
	std::set<int> tradedPairs;
	
	for (const PortfolioTrade& thisTrade : armResult.trades) { //every trade in this arm
		tradedPairs.insert(thisTrade.pair);
		gross += thisTrade.grossPnl;
		cost += thisTrade.cost;
		borrow += thisTrade.borrow;
		if (thisTrade.exitDate == 0) {
			open += 1;
		}
		else {
			closed += 1;
			holdingDays += thisTrade.holdingDays;
			if (thisTrade.netPnl > 0) { //After costs
				wins += 1;
			}
			if (thisTrade.reason == ExitReason::Stop) 
			{
				stops += 1;
			} 
			if (thisTrade.reason == ExitReason::Timeout) 
			{
				timeouts += 1;
				
			}
		}
		
	}

	return {closed, open, wins, stops, timeouts, tradedPairs.size(), gross, cost, borrow, holdingDays};

} 

//prints everything for an arm -> trades, money + limits
void printArm(const ResearchConfig& config, const ResearchResult& result, int arm) 
{
	int firstTestDate = result.firstTestDate;
	const ArmResult& armResult = result.arm[arm];
	TradeTally tally = tallyTrades(armResult);
	double grossSum = 0;
	double grossMax = 0;
	size_t days = 0;
	for (const DailyRow& thisRow : armResult.daily) {
		if (thisRow.date >= firstTestDate) {
			grossSum += thisRow.gross;
			grossMax = std::max(grossMax,thisRow.gross);
			days += 1;
		}
	}
	double winRate = 0.0;
	double averageHold = 0.0;
	if (tally.closed > 0) 
	{
		winRate = 100.0 * (double)tally.wins / (double)tally.closed;
		averageHold = tally.holdingDays / (double)tally.closed;
	}
	double averageGross = 0.0;
	
	if (days > 0) {
		averageGross = 100.0 * grossSum / (double)days / config.capital;
	}
	
	std::cout << "\n[" << armLabel(arm) << "] " << armName(arm) << "\n";
	std::cout << std::fixed << std::setprecision(1) << "    " << tally.closed << " round trips in " << tally.pairs;
	std::cout << " distinct pairs (" << tally.open << " still open), ";
	std::cout << winRate << "% winners, average hold ";
	std::cout << averageHold << " days, " << tally.stops;
	std::cout << " stops, " << tally.timeouts << " timeouts\n";
	std::cout << std::setprecision(0) << "    gross $" << tally.gross << "   costs $" << tally.cost << "   borrow $";
	std::cout << tally.borrow << "   net $" << tally.gross - tally.cost - tally.borrow << std::setprecision(1);
	std::cout << "   average gross exposure " << averageGross;
	std::cout << "% of capital, peak " << 100.0 * grossMax / config.capital << "%\n";
	std::cout << "    risk layer: " << armResult.orders << " opening orders (order-days), " << armResult.approved;
	std::cout << " approved, of which " << armResult.scaledByTradeCap;
	std::cout << " shrunk to the per-trade cap. refused: " << armResult.refusedBookCap << " by the book cap, ";
	std::cout << armResult.refusedTickerCap << " by a ticker cap, " << armResult.refusedNoRisk;
	std::cout << " no volatility estimate. the hedge-ratio guard stopped " << armResult.betaRefusals;

	std::cout << " order-days before they became orders\n";
	
	std::cout << std::defaultfloat << std::setprecision(6);
	
	
	if (armResult.stranded) {
		std::cout << "    " << armResult.stranded << " positions closed early because their pair's prices stopped\n";
	}
	
	if (armResult.withdrawn) {
		std::cout << "    " << armResult.withdrawn;
		std::cout << " approved entries withdrawn: the pair failed the next window's screen before the fill\n";

	}

	if (std::abs(armResult.reconcile) > 0.01) { // more than 1 cent out
		std::cout << "    !! daily P&L and trade P&L disagree by $" << armResult.reconcile << "\n";
		
	}
	
	for (const ReportPeriod& thisPeriod : reportPeriods(config, result)) {
		printPeriod(thisPeriod.label.c_str(), armResult, config.capital, thisPeriod.from, thisPeriod.until);
	}
}

	
//prints Kalman against static for each window
void printWindowTable(const ResearchConfig& config, const ResearchResult& result)
{
	std::cout << "\nper window (return on capital):\n";
	
	std::cout << "  window        selected   kalman  entries   static  entries   kalman ahead\n";
	size_t ahead = 0;
	size_t counted = 0;

	for (size_t window = 0; window < result.windows.size(); window++) 
	{
		const WindowRow& windowRow = result.windows[window];
		if (windowRow.from <= result.lastDate) 
		{
			double pnl[2] = {0, 0}; //0 = Kalman, 1 = static
			size_t entries[2] = {0, 0};
			int headlineArms[2] = {ARM_KALMAN, ARM_STATIC};
			
			for (int second = 0; second < 2; second++) { //1st ->Kalman, 2nd ->static
				for (const DailyRow& thisRow : result.arm[headlineArms[second]].daily) {
					if (thisRow.date >= windowRow.from && thisRow.date <= windowRow.until) {
						pnl[second] += thisRow.pnl;
					}
				}
				for (const PortfolioTrade& thisTrade : result.arm[headlineArms[second]].trades)
				{
					if (thisTrade.window == (int)window) {
						
						entries[second] += 1;
					}
				}
			}
			counted += 1;
			std::string kalmanAhead = "no";

			if (pnl[0] > pnl[1]) 
			{
				kalmanAhead = "yes";
				ahead += 1;
			}
			std::cout << "  " << dateToString(windowRow.from) << std::right << std::setw(10) << windowRow.selected;
			std::cout << std::fixed << std::setprecision(2) << std::setw(8) << 100.0 * pnl[0] / config.capital << "%";
			std::cout << std::setw(8) << entries[0] << std::setw(8) << 100.0 * pnl[1] / config.capital << "%";
			std::cout << std::setw(8) << entries[1] << "   " << kalmanAhead << "\n";
			std::cout << std::defaultfloat << std::setprecision(6);
		}
		
	}
	std::cout << "  kalman ahead in " << ahead << " of " << counted << " windows\n";
	
}

// prints speed + a list of files that were saved
void printFooter(const ResearchConfig& config, const ResearchResult& result) {
	if (config.fill == FillModel::NextOpen) {
		std::cout << "\nfills that used the bar's close because an open was unusable: " << result.closeFallbackFills;
		std::cout << "\n";
	}

	std::cout << "event loop: " << result.pairBars << " pair-bars in " << std::fixed << std::setprecision(3);
	std::cout << result.seconds << " s -> " << std::setprecision(0) << (double)result.pairBars / result.seconds;
	std::cout << " pair-bars/s (1 thread, every arm, with the risk layer)\n";
	std::cout << std::defaultfloat << std::setprecision(6);
	if (!config.outPrefix.empty()) {
		std::cout << "written: " << config.outPrefix;
		std::cout << "_daily.csv, _trades.csv, _tradepnl.csv, _windows.csv, _screen.csv, _summary.csv, _market.csv\n";
	}
	
}
}

//prints the whole report
void printResearch(const ResearchConfig& config, const ResearchResult& result) {
	printHeader(config, result);
	printFunnel(result);
	for (int arm = 0; arm < ARM_COUNT; arm++) { //only prints the arms that ran
		if (config.arms[arm]) 
		{
			printArm(config, result, arm);
		}
	}
	if (config.arms[ARM_KALMAN] && config.arms[ARM_STATIC]) {
		printWindowTable(config, result);
	}

	printFooter(config,result);
}
namespace {


/**
 * Options
 */

//only turns on the arms that're listed
void parseArms(const std::string& names, bool arms[ARM_COUNT]) {
	for (int count = 0; count < ARM_COUNT; count++)
	{
		
		arms[count] = false;
	}
	std::stringstream list(names);
	std::string name;
	
	//goes through each name in a list
	while (std::getline(list, name, ',')) {
		bool found = false;

		for (int count = 0; count < ARM_COUNT; count++) { //checks it against every name
			if (name == armLabel(count) || name == armName(count)) { //short or long name
				arms[count] = true;
				found = true;
			}
			
		}
		
		if (!found) {
			throw std::runtime_error("unknown arm " + name + " (K, S, KS, SR, ST)");
		}
	}
	
}

// gets the value that comes after an option e.g --end 2020-01-01
std::string nextValue(int argc, char* argv[], int& position) {
	if (position + 1 >= argc) 
	{
		throw std::runtime_error(std::string(argv[position]) + " needs a value");
	}
	position += 1;
	return argv[position];
}
	
//turns the arguments into settings 
ResearchConfig parseWalkForwardArgs(int argc, char* argv[]) {
	ResearchConfig config;
	config.pairList = argv[2];
	
	for (int index = 3; index < argc; index++) { //every argument after list of pairs
		std::string arg = argv[index];
		if (arg == "--out") {
			config.outPrefix = nextValue(argc, argv, index);
		}
		else if (arg == "--members") {
			config.membersFile = nextValue(argc, argv, index);
		}
		else if (arg == "--data-fixes") {
			config.dataFixesFile = nextValue(argc, argv, index);
			if (config.dataFixesFile == "none")
			{
				config.dataFixesFile.clear();
			}
		} else if (arg == "--end") {
			config.dataEnd = dateToInt(nextValue(argc, argv, index));
		}
		else if (arg == "--quiet") {
			config.quiet = true;
		}
		else if (arg == "--first-year") {
			config.firstTestYear = std::stoi(nextValue(argc, argv, index));
		}
		else if (arg == "--no-exclude") {
			config.exclude.clear();
		} else if (arg == "--threads") {
			config.threads = (unsigned)std::stoul(nextValue(argc, argv, index));
		}
		else if (arg == "--fill") {
			std::string choice = nextValue(argc, argv, index);
			
			if (choice == "close")
			{
				config.fill = FillModel::SameClose;
			}
			else if (choice == "open") {
				config.fill = FillModel::NextOpen;
			}
			else {
				throw std::runtime_error("--fill takes close or open");
			}
		}
		else if (arg == "--cost-bp") {
			config.costPerExecution = std::stod(nextValue(argc, argv, index)) * 1e-4;
		}
		else if (arg == "--borrow-bp") {
			config.borrowPerYear = std::stod(nextValue(argc, argv, index)) * 1e-4;
		}
		else if (arg == "--no-pit") {//Can use a share b4 it joined index 
			config.pointInTime = false;
		}
		else if (arg == "--rebase") {
			config.rebase = std::stod(nextValue(argc, argv, index));
		}
		else if (arg == "--swap") { //A + B other way round
			config.swapLegs = true;
		}
		else if (arg == "--no-hl-gate") {
			config.halfLifeGate = false;
		}
		else if (arg == "--sizing") {
			std::string choice = nextValue(argc, argv, index);
			if (choice == "gross") {
				config.equalRisk = false;
			}
			else if (choice == "risk") {
				config.equalRisk = true;
			}
			else 
			{
				throw std::runtime_error("--sizing takes risk or gross");
			}
		}
		else if (arg == "--no-caps") { 
			config.caps = false;
		}
		else if (arg == "--stop-z") {
			config.base.trade.stopZ = std::stod(nextValue(argc, argv, index));
		}
		else if (arg == "--entry-z") {
			config.base.trade.entryZ = std::stod(nextValue(argc, argv, index));
		}
		else if (arg == "--kalman-q") {
			config.base.kalman.Q = std::stod(nextValue(argc, argv, index));
		}
		else if (arg == "--z-window") {
			config.base.zWindow = (size_t)std::stoul(nextValue(argc, argv, index));
		}
		else if (arg == "--select-margin") {
			config.selectMargin = std::stod(nextValue(argc, argv, index));
		}
		else if (arg == "--last-year") {
			config.lastTestYear = std::stoi(nextValue(argc, argv, index));
		}
		else if (arg == "--design-until") {
			config.designUntil = dateToInt(nextValue(argc, argv, index));
		}
		else if (arg == "--window-months") {
			config.windowMonths = std::stoi(nextValue(argc, argv, index));
		}
		else if (arg == "--arms") {
			parseArms(nextValue(argc, argv, index), config.arms);
		} else {
			throw std::runtime_error("unknown option " + arg);
		}
	}
	
	return config;
}
}

	
int runWalkForwardCommand(int argc, char* argv[]) //"BackTester walkforward"
{
	if (argc < 3) {
		throw std::runtime_error("usage: BackTester walkforward <pairList.csv> [--out PREFIX] [--arms K,S,KS,SR,ST]\n  sensitivities (each changes one thing in the pre-registered configuration):\n"
				"  --fill close | --cost-bp X | --borrow-bp X | --no-pit | --rebase X | --swap | --no-hl-gate |\n  --sizing gross | --no-caps | --window-months 6");
	}
	
	ResearchConfig config = parseWalkForwardArgs(argc, argv);
	ResearchResult result = runResearch(config);
	
	if (!config.quiet) {
		printResearch(config, result);
	}
	writeResearch(config, result);
	if (config.quiet) 
	{
		std::cout << "walkforward: done (" << result.pairBars << " pair-bars), output: " << config.outPrefix;
		std::cout << "_*.csv\n";
	}
	return 0;
}
