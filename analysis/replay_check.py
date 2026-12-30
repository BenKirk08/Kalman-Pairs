#trading rules written again w/out looking at C++ -> has to make exactly the same trades

import csv
import math
import sys
	

#settings
CAPITAL = 10000.0 #dollars in A
ENTRY_Z = 2.0
MAX_ENTRY_Z = 3.5
EXIT_Z = 0.0
STOP_Z = 3.5
TIMEOUT_HALF_LIVES = 5.0
COST_BPS = 0.0005 #0.05% each time x 4
HALF_LIFE_MIN, HALF_LIFE_MAX = 0.5, 30.0
WARM_UP = 750
BETA_MIN, BETA_MAX = 0.25, 4.0

	
TOLERANCE = 1e-9 #biggest difference allowed

BAR_NUMBERS = ["openA", "openB", "closeA", "closeB", "lnA", "lnB", "alpha", "beta", "z", "zMean", "zSd", "johansenOK", "gateMeanReverting", "gateHalfLife", "frozenHalfLife"] #columns that're needed
TRADE_EXACT = ["signalBar", "entryBar", "exitBar", "direction", "exitReason"]  #must be exactly the same
TRADE_NUMBERS = ["zEntry", "zExit", "sharesA", "sharesB", "entryPriceA", "entryPriceB", "exitPriceA", "exitPriceB", "pnl", "cost"] # Can be slightly different
	

#
# Reading the files
#

def numberOrNone(text):
	#Blank -> there wasn't a value that day
	text = text.strip()
	return None if text == "" else float(text)

def loadBars(prefix):
	bars = []
	with open(prefix + "_bars.csv", newline="") as file:
		for row in csv.DictReader(file):
			bar = {name: numberOrNone(row[name]) for name in BAR_NUMBERS}
			bar["bar"] = int(row["bar"])
			bar["date"] = row["date"]  # type: ignore
			bars.append(bar)
	for i in range(1, len(bars)):
		if bars[i]["bar"] != bars[i - 1]["bar"] + 1:
			#Days have to be in a row or next day means nothing
			raise ValueError(f"bars are not consecutive: {bars[i - 1]['bar']} is followed by {bars[i]['bar']}")
	return bars
	
def loadTrades(prefix):
	trades = []
	with open(prefix + "_trades.csv", newline="") as file:
		for row in csv.DictReader(file):
			trade = {name: float(row[name]) for name in TRADE_NUMBERS}
			
			for name in ("signalBar", "entryBar", "exitBar", "direction"):
				trade[name] = int(row[name])
			trade["exitReason"] = row["exitReason"].strip()  # type: ignore
			trades.append(trade)
	return trades
	
	
	
#
# The trading rules
#

def isOne(value):
	return value is not None and value == 1.0
	

def entryAllowed(bar):
	#all have to be true (blank counts as false)
	z, beta, halfLife = bar["z"], bar["beta"], bar["gateHalfLife"]
	if not (ENTRY_Z < abs(z) < MAX_ENTRY_Z): #too big -> probably broken
		return False
	if bar["bar"] - 1 < WARM_UP: #needs enough history 1st
		return False
	if not isOne(bar["johansenOK"]):
		return False
	if (not isOne(bar["gateMeanReverting"]) or halfLife is None or not (HALF_LIFE_MIN <= halfLife <= HALF_LIFE_MAX)):
		return False
	if beta is None or not (BETA_MIN <= beta <= BETA_MAX):
		return False
	return True


def makeEntryOrder(bar):
	#saves everything trade needs on a day its decided
	z, beta, halfLife = bar["z"], bar["beta"], bar["frozenHalfLife"]
	timeoutDays = 0 #0-> no limit
	if halfLife is not None and halfLife >= 0:
		timeoutDays = max(1, math.ceil(TIMEOUT_HALF_LIVES * halfLife)) #round up + at least 1
	return {
		"signalBar": bar["bar"],
		"direction": 1 if z < 0 else -1, #1 = long A short B
		"zEntry": z,
		"alpha0": bar["alpha"],
		"beta0": beta,
		"mean0": bar["zMean"],
		"sd0": bar["zSd"],
		"timeoutDays": timeoutDays,
		"sharesA": CAPITAL
		/ bar["closeA"], #uses price from day its decided
		"sharesB": beta * CAPITAL / bar["closeB"],
	}
	
def exitSignal(trade, bar):
	#Today's prices w/the hedge from day it was decided
	spread = bar["lnA"] - (trade["alpha0"] + trade["beta0"] * bar["lnB"])
	zHold = (spread - trade["mean0"]) / trade["sd0"]
	direction = trade["direction"]
	target = (direction == 1 and zHold >= -EXIT_Z) or (direction == -1 and zHold <= EXIT_Z)  #Back to normal
	stop = (direction == 1 and zHold < -STOP_Z) or (direction == -1 and zHold > STOP_Z) #Got even worse
	timeout = (not target and not stop and trade["timeoutDays"] > 0 and bar["bar"] - trade["signalBar"] >= trade["timeoutDays"]) #counted from day it was decided
	if stop:
		return "stop", zHold
	if target:
		return "target", zHold
	if timeout:
		return "timeout", zHold
	return None, zHold

def openFillPrices(bar):
	#bought at open (no open for 1-> both use close)
	if bar["openA"] is None or bar["openB"] is None:
		return bar["closeA"], bar["closeB"]
	return bar["openA"], bar["openB"]
	

def closeTrade(trade, bar, priceA, priceB, reason, zExit):
	#works out profit + cost once its sold
	sharesA, sharesB = trade["sharesA"], trade["sharesB"]
	entryA, entryB = trade["entryPriceA"], trade["entryPriceB"]
	trade["exitBar"] = bar["bar"]
	trade["exitPriceA"], trade["exitPriceB"] = priceA, priceB
	trade["zExit"] = zExit
	trade["exitReason"] = reason
	trade["pnl"] = trade["direction"] * (sharesA * (priceA - entryA) - sharesB * (priceB - entryB)) #-1 flips both
	trade["cost"] = COST_BPS * (sharesA * entryA + sharesB * entryB + sharesA * priceA + sharesB * priceB)
	return trade
	
def replay(bars, fill):
	#goes through each day once + returns finished  trades
	atOpen = fill == "open"
	trades = []
	position = None #None -> no trade
	pendingEntry = None #waiting to buy tomorrow
	pendingExit = (
		None #waiting to sell tomorrow
	)
	coolOff = False #wait for z to go back to normal after a stop
	
	for bar in bars:
		#1-> yesterday's order goes through
		if pendingEntry is not None:
			position = pendingEntry
			position["entryBar"] = bar["bar"]
			position["entryPriceA"], position["entryPriceB"] = openFillPrices(bar)
			pendingEntry = None
		elif pendingExit is not None:
			priceA, priceB = openFillPrices(bar)
			reason, zExit = pendingExit
			trades.append(closeTrade(position, bar, priceA, priceB, reason, zExit))
			coolOff = coolOff or reason in ("stop", "timeout") #target doesnt need to wait
			position = None
			pendingExit = None
		
		#2 -> decide what to do today
		if position is not None:
			#has a trade-> check if it should sell
			reason, zHold = exitSignal(position, bar)

			if reason is not None:
				if atOpen:
					pendingExit = (reason, zHold)
				else:
					trades.append(closeTrade(position, bar, bar["closeA"], bar["closeB"], reason, zHold))
					coolOff = coolOff or reason in ("stop", "timeout")
					position = None
		elif pendingEntry is None and pendingExit is None and bar["z"] is not None:
			#no trade -> check if it should buy
			if coolOff:
				if abs(bar["z"]) < ENTRY_Z:
					coolOff = False #can buy again from tomorrow
			elif entryAllowed(bar):
				order = makeEntryOrder(bar)
				if atOpen:
					pendingEntry = order #goes through tomorrow
				else:
					position = order # goes through now
					position["entryBar"] = bar["bar"]
					position["entryPriceA"], position["entryPriceB"] = (bar["closeA"], bar["closeB"])
	#No days left -> open trades dont count
	return trades

#
# Comparing trades
#

def numberDifference(mine, theirs):
	#small numbers use normal difference, big ones use a share
	return abs(mine - theirs) / max(1.0, abs(mine), abs(theirs))


	
def describeTrade(trade):
	return (f"signal {trade['signalBar']} entry {trade['entryBar']} exit {trade['exitBar']} " f"direction {trade['direction']} {trade['exitReason']}")


def compareTrades(mine, theirs):
	#returns if they match, 1st thing thats different + biggest difference 
	firstMismatch = None
	largest = 0.0
	for i in range(min(len(mine), len(theirs))):
		replayTrade, engineTrade = mine[i], theirs[i]
		wrongFields = [name for name in TRADE_EXACT if replayTrade[name] != engineTrade[name]]
		if wrongFields:
			#different trade -> stop as rest won't match either
			if firstMismatch is None:
				firstMismatch = (f"trade {i + 1}: {', '.join(wrongFields)} differ -> replay: {describeTrade(replayTrade)} | " f"engine: {describeTrade(engineTrade)}")
			break
		for name in TRADE_NUMBERS:
			difference = numberDifference(replayTrade[name], engineTrade[name])
			if difference != difference:
				difference = float("inf") # NaN never matches
			largest = max(largest, difference)
			
			if difference > TOLERANCE and firstMismatch is None:
				firstMismatch = (f"trade {i + 1} (signal bar {engineTrade['signalBar']}): {name} replay={replayTrade[name]!r} " f"engine={engineTrade[name]!r}")
	if firstMismatch is None and len(mine) != len(theirs): #all match but 1 list's longer
		longer, who = ((mine, "replay") if len(mine) > len(theirs) else (theirs, "engine"))
		extra = longer[min(len(mine), len(theirs))] # 1st extra trade
		firstMismatch = (f"trade count replay={len(mine)} engine={len(theirs)} -> first trade only the {who} has: " f"{describeTrade(extra)}")
	return firstMismatch is None, firstMismatch, largest



#
# Main
#

def parseArguments(argv):
	#gets each file + whether it buys at open or close 
	runs = []
	fill = "auto"
	i = 0
	while i < len(argv):
		arg = argv[i]
		
		if arg == "--fill" or arg.startswith("--fill="):
			if arg == "--fill":
				i += 1
				value = (argv[i] if i < len(argv) else "")   #nothing after it -> gives the error later
			else:
				value = arg[len("--fill=") :]
			if value not in ("open", "close", "auto"):
				sys.exit(f"--fill needs open, close or auto, got '{value}'")
			fill = value
		elif arg.startswith("--"):
			sys.exit(f"unknown option {arg}")
		else:
			for ending in ("_bars.csv", "_trades.csv"): #Full file name's ok too
				if arg.endswith(ending):
					arg = arg[: -len(ending)]
			inferred = ("close" if arg.endswith("_close") else "open") #open's normal 1
			runs.append((arg, inferred if fill == "auto" else fill))
		i += 1
	return runs
	
def main():
	runs = parseArguments(sys.argv[1:])
	if not runs:
		sys.exit("usage: replay_check.py [--fill open|close] <tracePrefix> [<tracePrefix> ...]")
	
	failed, unreadable = 0, 0
	
	for prefix, fill in runs:
		try:
			bars = loadBars(prefix)
			engineTrades = loadTrades(prefix)
		except (OSError, KeyError, ValueError) as problem:
			print(f"ERROR {prefix} (fill {fill}): cannot read the trace -> {problem}")
			unreadable += 1
			continue
		try:
			replayTrades = replay(bars, fill)
		except (TypeError, ZeroDivisionError) as problem:
			#value's missing that rules need
			print(f"ERROR {prefix} (fill {fill}): the rules needed a value the bars file does not have -> {problem}")
			unreadable += 1
			continue
		identical, firstMismatch, largest = compareTrades(replayTrades, engineTrades)
		line = (f"{'OK   ' if identical else 'FAIL '} {prefix} (fill {fill}): {len(bars)} bars, " f"engine {len(engineTrades)} trades, replay {len(replayTrades)} trades, " f"largest numeric difference {largest:.3g}")
		if not identical:
			line += f" -> first mismatch: {firstMismatch}"
			failed += 1
		print(line)
	
	if unreadable:
		sys.exit(2) #Couldnt read it
	if failed:
		sys.exit(1) #didn't match
	
if __name__ == "__main__":
	main()


