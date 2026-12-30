#monte carlo tests-> checks if results are skill or just luck (all trades come from the C++, Python only shuffles  them)

import argparse
import os
import shutil
import subprocess
import sys
	
import numpy as np
import pandas as pd
	
PROJECT = os.path.dirname(os.path.dirname(os.path.abspath(__file__))) #analysis/-> project folder
OUT_FOLDER = os.path.join("Data", "Output", "montecarlo")  #where C++ saves its runs
TRADING_DAYS = 252.0
MIN_TRADES = 5 # less trades than this don't mean anything


#runs that C++ saves -> 2 are only there to check tests work
RUNS = [("v_ma", "real"), ("xom_cvx", "real"), ("cuk_ccl", "real"), ("cola_pepsi", "real"), ("syn_fast", "control: edge built in"), ("syn_indep", "control: no edge")]
	
#
# Running the C++
#

def runBinary(binary, args):
	#Runs C++ program from the project folder
	completed = subprocess.run([binary] + args, cwd=PROJECT, capture_output=True, text=True)
	if completed.returncode != 0:
		raise RuntimeError(f"c++ failed ({' '.join(args)}):\n{completed.stdout}{completed.stderr}")
	return completed.stdout

def loadRun(name):
	prefix = os.path.join(OUT_FOLDER, name)
	daily = pd.read_csv(prefix + "_daily.csv")
	trades = pd.read_csv(prefix + "_trades.csv")
	params = pd.read_csv(prefix + "_params.csv").iloc[0] #1 row -> costs + answers from C++
	return daily, trades, params
	
#
# Maths (same as the C++)
#
	

def tradePnl(closeA, closeB, betaPrior, entryIndex, exitIndex, direction, capital, costBps, commission):
	#same sums as the C++-> shares dont change after buying
	entryA, entryB = (closeA[entryIndex], closeB[entryIndex]) # Row i already has right prices
	exitA, exitB = closeA[exitIndex], closeB[exitIndex]
	sharesA = capital / entryA
	sharesB = (betaPrior[entryIndex] * capital / entryB) #B gets beta x dollars in A
	pnl = direction * (sharesA * (exitA - entryA) - sharesB * (exitB - entryB)) #long A short B or other way round
	entryNotional = (sharesA * entryA + sharesB * entryB) #total dollars in both
	exitNotional = (sharesA * exitA + sharesB * exitB) #same shares at the selling price
	cost = (costBps * (entryNotional + exitNotional) + 4.0 * commission) #2 to buy + 2 to sell
	return pnl, cost, pnl - cost

	

def liveWindow(dailyPnl):
	#1st to last day w/any profit
	nonZero = np.flatnonzero(dailyPnl != 0.0)

	if len(nonZero) == 0:
		return None
	return dailyPnl[nonZero[0] : nonZero[-1] + 1] #+1-> the last day's included

def sharpeOf(dailyPnl, capitalBase):
	#Sharpe for a year-> average / sd x sqrt(252)
	returns = dailyPnl / capitalBase
	sd = returns.std(ddof=1)
	return (0.0 if sd == 0 else returns.mean() / sd * np.sqrt(TRADING_DAYS)) #no movement-> 0

def maxDrawdownOf(dailyPnl):
	#biggest drop from highest point
	equity = np.cumsum(dailyPnl)
	peak = np.maximum(0.0, np.maximum.accumulate(equity))
	return float((peak - equity).max())

#
# Checking Python gets the same as C++
#


def verifyRun(name, daily, trades, params):
	#has to match C++ exactly or nothing after this can be trusted
	problems = []
	dailyPnl = daily["dailyPnl"].to_numpy()
	
	if len(trades) == 0:
		return problems #No trades-> nothing to check

	#1 -> profit of each day has to add up to profit of each trade
	if (abs(dailyPnl.sum() - params["netPnl"]) > 0.01): #To nearest cent
		problems.append(f"daily P&L sums to {dailyPnl.sum():.4f} but c++ net is {params['netPnl']:.4f}")
	
	#2-> Sharpe + biggest drop
	capitalBase = trades["entryNotional"].mean()
	window = liveWindow(dailyPnl)
	if abs(capitalBase - params["avgExposure"]) > 1e-6:
		problems.append(f"capital base {capitalBase} vs c++ {params['avgExposure']}")
	if abs(sharpeOf(window, capitalBase) - params["sharpe"]) > 1e-9:
		problems.append(f"sharpe {sharpeOf(window, capitalBase)} vs c++ {params['sharpe']}")
	if abs(maxDrawdownOf(window) - params["maxDrawdown"]) > 1e-6:
		problems.append(f"max drawdown {maxDrawdownOf(window)} vs c++ {params['maxDrawdown']}")
	
	#3-> profit + cost of every trade
	dateToIndex = {date: i for i, date in enumerate(daily["date"])}
	entryIndex = (trades["entryDate"].map(dateToIndex).to_numpy()) #date -> row number
	exitIndex = trades["exitDate"].map(dateToIndex).to_numpy()
	pnl, cost, net = tradePnl(
		daily["closeA"].to_numpy(),
		daily["closeB"].to_numpy(),
		daily["betaPrior"].to_numpy(),
		entryIndex,
		exitIndex,
		trades["direction"].to_numpy(),
		params["capital"],
		params["costBps"],
		params["commissionPerExecution"],
	)
	worst = max(np.abs(pnl - trades["pnl"]).max(), np.abs(cost - trades["cost"]).max(), np.abs(net - trades["netPnl"]).max())
	
	if worst > 0.01:
		problems.append(f"trade P&L rebuild off by up to ${worst:.6f}")
	if (exitIndex - entryIndex != trades["holdingDays"].to_numpy()).any(): # days held
		problems.append("holding days dont match entry/exit dates")
	return problems
	
#
# Test 1 -> shuffling blocks of days
#

def blockBootstrap(window, capitalBase, blockLength, nResamples, rng):
	#picks blocks of days instead of single days as a trade lasts a few days
	nDays = len(window)
	nBlocks = int(np.ceil(nDays / blockLength)) #Enough blocks  to fill it + extra's cut off after
	sharpes, nets, drawdowns = [], [], []
	for start in range(0, nResamples, 500): #500 at a time so it doesn't use too much memory
		chunkSize = min(500, nResamples - start)
		blockStarts = rng.integers(0, nDays, size=(chunkSize, nBlocks)) #random start for each block
		indices = ((blockStarts[:, :, None] + np.arange(blockLength)[None, None, :]) % nDays) #goes back to the start if it runs off the end
		sample = window[indices.reshape(chunkSize, -1)[:, :nDays]] #joins blocks together
		
		returns = sample / capitalBase
		sd = returns.std(axis=1, ddof=1) #1 sd for each shuffle
		sharpes.append(np.where(sd > 0, returns.mean(axis=1) / np.where(sd > 0, sd, 1.0), 0.0) * np.sqrt(TRADING_DAYS)) # sd of 0 -> Sharpe of 0
		nets.append(sample.sum(axis=1))
		equity = np.cumsum(sample, axis=1)
		peak = np.maximum(0.0, np.maximum.accumulate(equity, axis=1))  # same as maxDrawdownOf but does every shuffle at once
		drawdowns.append((peak - equity).max(axis=1))
	return np.concatenate(sharpes), np.concatenate(nets), np.concatenate(drawdowns)

def runBootstrap(daily, trades, blockLength, nResamples, rng):
	#Test 1 -> how sure can we be of the Sharpe, profit + biggest drop
	window = liveWindow(daily["dailyPnl"].to_numpy())
	capitalBase = trades["entryNotional"].mean() #same as C++ uses
	sharpes, nets, drawdowns = blockBootstrap(window, capitalBase, blockLength, nResamples, rng)
	return {
		"sharpe": sharpeOf(window, capitalBase),
		"sharpeLo": np.percentile(sharpes, 2.5),
		"sharpeHi": np.percentile(
			sharpes, 97.5
		),  #middle 95%
		"probSharpeAbove0": (sharpes > 0).mean(),
		"net": window.sum(),  # type: ignore
		"netLo": np.percentile(nets, 2.5),
		"netHi": np.percentile(nets, 97.5),
		"maxDD": maxDrawdownOf(window),
		"maxDDLo": np.percentile(drawdowns, 2.5),
		"maxDDHi": np.percentile(drawdowns, 97.5),
	}

	
#
# Test 2 -> random days
#

def placeRandomTrades(holds, allowedDays, nDays, rng):
	#puts each trade on a random day w/o any overlapping
	occupied = np.zeros(nDays, dtype=bool)
	entries, exits, skipped = [], [], 0
	for hold in sorted(holds, reverse=True): #Longest 1st as they're hardest to fit
		for _ in range(200): #gives up after 200 tries
			entryDay = allowedDays[rng.integers(len(allowedDays))]
			exitDay = entryDay + hold
			
			if (exitDay > nDays - 1 or occupied[entryDay : exitDay + 1].any()): #Doesn't fit-> try again
				continue
			occupied[entryDay : exitDay + 1] = (
				True #Can't buy on a day another trade ends
			)
			entries.append(entryDay)
			exits.append(exitDay)
			break
		else: #only gets here if none of the tries fit
			skipped += 1
	return np.array(entries, dtype=int), np.array(exits, dtype=int), skipped

def runNullTest(daily, trades, params, nSimulations, rng):
	#Test 2-> same trades but on random days in random directions. if these do just as well then z has no skill
	closeA, closeB = daily["closeA"].to_numpy(), daily["closeB"].to_numpy()
	betaPrior = daily["betaPrior"].to_numpy()
	allowedDays = np.flatnonzero(daily["canEnter"].to_numpy() == 1) # 1-> C++ was allowed to buy that day
	holds = trades["holdingDays"].to_numpy()
	nDays = len(closeA)
	
	realNet = trades["netPnl"].sum()
	nullNets = np.empty(nSimulations)
	skippedTotal = 0
	
	for sim in range(nSimulations):
		entries, exits, skipped = placeRandomTrades(holds, allowedDays, nDays, rng)
		skippedTotal += skipped
		directions = rng.choice([-1, 1], size=len(entries)) #50/50 long or short
		_, _, net = tradePnl(closeA, closeB, betaPrior, entries, exits, directions, params["capital"], params["costBps"], params["commissionPerExecution"])
		nullNets[sim] = net.sum()

	
	#+1 as the real 1 counts too -> so can never be 0 
	pValue = (np.sum(nullNets >= realNet) + 1) / (nSimulations + 1)
	return {
		"realNet": realNet,
		"nullMean": nullNets.mean(),
		"nullLo": np.percentile(nullNets, 2.5),
		"nullHi": np.percentile(nullNets, 97.5),
		"pValue": pValue,
		"skippedRate": skippedTotal
		/ (
			nSimulations * max(len(holds), 1)
		), #Share of trades that didn't fit
		"expectedNullMean": -trades["cost"].mean()
		* len(holds), #random directions cancel out-> only costs are left
	}

#
# Test 3 -> made up prices
#

SYNTHETIC_DATES = np.arange(np.datetime64("2016-07-05"), np.datetime64("2026-07-03"), dtype="datetime64[D]") #Last day isn't included
SYNTHETIC_DATES = SYNTHETIC_DATES[np.is_busday(SYNTHETIC_DATES)] #weekdays only
SPREAD_SD = 0.015 #same size for each -> only speed changes

def makeSyntheticPaths(halfLife, nPaths, rng):
	#makes pairs of prices that come back together at a set speed
	nDays = len(SYNTHETIC_DATES)
	lnB = np.log(50.0) + np.cumsum(0.0003 + 0.015 * rng.standard_normal((nPaths, nDays)), axis=1) #B starts near 50
	spread = np.zeros((nPaths, nDays))
	if (halfLife is None): #None -> never comes back together
		spread = np.cumsum(0.006 * rng.standard_normal((nPaths, nDays)), axis=1) #nothing  pulls it back
	else:
		theta = 1.0 - 0.5 ** (1.0 / halfLife) #how much of the gap closes each day
		shock = SPREAD_SD * np.sqrt(1.0 - (1.0 - theta) ** 2) #random part of each day 
		spread[:, 0] = SPREAD_SD * rng.standard_normal(nPaths) #starts somewhere normal
		epsilon = rng.standard_normal((nPaths, nDays))
		for t in range(1, nDays):
			spread[:, t] = (1.0 - theta) * spread[:, t - 1] + shock * epsilon[:, t] #some of yesterday's gap + today's random part
	lnA = (np.log(40.0) - np.log(50.0) + lnB + spread) #A's near 40 when B's 50
	return np.exp(lnA), np.exp(lnB), spread

def writePriceFile(path, close):
	#saves prices to a CSV (only close matters so rest just copy it)
	lines = ["Date,Open,High,Low,Close,Volume"]
	for date, price in zip(SYNTHETIC_DATES, close):
		lines.append(f"{date},{price:.4f},{price:.4f},{price:.4f},{price:.4f},1000000")
	with open(path, "w") as file:
		file.write("\n".join(lines) + "\n")

	
def fittedHalfLife(spread):
	#gets half-life back out-> checks made up prices are right
	x, y = (spread[:-1], np.diff(spread)) #X = yesterday, y = change to today
	slope = np.polyfit(x, y, 1)[0]
	return (-np.log(2.0) / np.log(1.0 + slope) if -1.0 < slope < 0.0 else np.nan) #No half-life -> NaN


def runSynthetic(binary, halfLives, nPaths, rng):
	#Test 3-> does it make more when pairs come back together faster
	tempFolder = os.path.join(OUT_FOLDER, "paths_tmp")
	rows, generatorChecks = [], []

	for halfLife in halfLives:
		label = "none" if halfLife is None else str(halfLife)
		os.makedirs(tempFolder, exist_ok=True) #deleted after each group
		closeA, closeB, spread = makeSyntheticPaths(halfLife, nPaths, rng)
		if halfLife is not None:
			generatorChecks.append((halfLife, np.nanmedian([fittedHalfLife(pathSpread) for pathSpread in spread]))) #Should be close to what was asked for
		
		listPath = os.path.join(tempFolder, "pairs.csv")
		with open(listPath, "w") as file: #list for C++ to read
			file.write("label,fileA,fileB\n")
			
			for pathIndex in range(nPaths):
				fileA = os.path.join(tempFolder, f"h{label}_p{pathIndex}_a.csv")
				fileB = os.path.join(tempFolder, f"h{label}_p{pathIndex}_b.csv")
				writePriceFile(fileA, closeA[pathIndex])
				writePriceFile(fileB, closeB[pathIndex])
				file.write(f"h{label}_p{pathIndex},{fileA},{fileB}\n")
		resultsPath = os.path.join(tempFolder, "results.csv")
		runBinary(binary, ["batch", listPath, resultsPath]) #C++ runs every pair
		results = pd.read_csv(resultsPath)
		results["halfLife"] = label
		rows.append(results)
		shutil.rmtree(tempFolder) #about 25MB so dont keep it
		print(f"  half-life {label:>4}: {nPaths} paths done")
	return pd.concat(rows, ignore_index=True), generatorChecks

def summariseSynthetic(allResults, halfLives):
	summary = []
	
	for halfLife in halfLives:
		label = "none" if halfLife is None else str(halfLife)
		group = allResults[allResults["halfLife"] == label]
		traded = group[group["trades"] >= MIN_TRADES]  #Too few trades dont mean anything
		summary.append(
			{
				"halfLife": label,
				"paths": len(group),
				"pathsTraded": len(traded),
				"avgTrades": group["trades"].mean(),
				"cointegratedShare": group[
					"cointegrated"
				].mean(), #0 or 1 so average is a share
				"netMean": group[
					"netPnl"
				].mean(), #profit uses every path but Sharpe only uses ones w/trades
				"netLo": group["netPnl"].quantile(0.025),
				"netHi": group["netPnl"].quantile(0.975),
				"sharpeMean": traded["sharpe"].mean() if len(traded) else np.nan,
				"sharpeLo": traded["sharpe"].quantile(0.025) if len(traded) else np.nan,
				"sharpeHi": traded["sharpe"].quantile(0.975) if len(traded) else np.nan,
				"probSharpeAbove0": (traded["sharpe"] > 0).mean()
				if len(traded)
				else np.nan,
			}
		)
	return pd.DataFrame(summary)
	
def plotSynthetic(summary, path):
	import matplotlib
	
	matplotlib.use("Agg") #Saves picture instead of opening a window
	import matplotlib.pyplot as plt
	
	labels = summary["halfLife"].tolist()
	x = np.arange(len(labels))
	figure, axes = plt.subplots(1, 2, figsize=(11, 4.2))
	
	for panel, column, title in [(axes[0], "sharpe", f"Sharpe ratio (paths with {MIN_TRADES}+ trades)"), (axes[1], "net", "Net P&L per path ($), all paths")]:
		mean, low, high = (summary[column + "Mean"], summary[column + "Lo"], summary[column + "Hi"]) #average, low + high
		panel.errorbar(x, mean, yerr=[mean - low, high - mean], fmt="o", capsize=5, color="#1f5fa8") # needs distance from average
		panel.axhline(0, color="grey", linewidth=0.8)
		panel.set_xticks(x)
		panel.set_xticklabels(labels)
		panel.set_xlabel("spread half-life (days)   ['none' = no reversion]")
		panel.set_title(title)
	figure.suptitle("Edge vs half-life: mean and 95% range across synthetic paths (final design, 10 years each)")
	figure.tight_layout()
	figure.savefig(path, dpi=130)
	plt.close(figure)

#
# Tests 4 to 6 -> lots of pairs at once
#
	

#Name in the files-> short name
ARM_NAMES = {"kalman": "K", "static": "S", "kalman_static_legs": "KS", "rolling_ols": "SR", "static_train_z": "ST"}
#Which arms get compared (picked b4 seeing any results)
DIFFERENCES = [("kalman", "static"), ("kalman", "kalman_static_legs"), ("kalman_static_legs", "static"), ("kalman", "rolling_ols"), ("static_train_z", "static")]


def portfolioSharpe(returns):
	#Sharpe ->same way every time
	sd = returns.std(ddof=1) #N-1 same as C++
	return 0.0 if sd == 0 else returns.mean() / sd * np.sqrt(TRADING_DAYS)

	
def loSE(sharpe, nDays):
	#how far out Sharpe could be
	return np.sqrt((1.0 + 0.5 * sharpe * sharpe / TRADING_DAYS) / (nDays / TRADING_DAYS))

def loadPortfolio(prefix):
	daily = pd.read_csv(prefix + "_daily.csv")
	trades = pd.read_csv(prefix + "_trades.csv", keep_default_na=False) #keep blanks as blanks (trade's still open)
	summary = pd.read_csv(prefix + "_summary.csv")
	tradeDays = pd.read_csv(prefix + "_tradepnl.csv") #profit of each trade on each day
	market = (pd.read_csv(prefix + "_market.csv") if os.path.exists(prefix + "_market.csv") else None) #no file -> test 6 is skipped
	return daily, trades, summary, tradeDays, market


def verifyPortfolio(daily, trades, summary, tradeDays):
	#Has to match C++ exactly or nothing after this can be trusted
	problems = []
	capital = float(summary["capital"].iloc[0])
	for _, row in summary.iterrows():
		armDaily = daily[(daily["arm"] == row["arm"]) & (daily["date"] >= row["from"]) & (daily["date"] <= row["until"])] #Dates are text but still sort properly
		returns = armDaily["pnl"].to_numpy() / capital
		if len(returns) != row["days"]:
			problems.append(f"{row['arm']} {row['period']}: {len(returns)} days vs c++ {row['days']}")
		elif (abs(portfolioSharpe(returns) - row["sharpe"]) > 1e-9): #only shows 1st problem
			problems.append(f"{row['arm']} {row['period']}: sharpe {portfolioSharpe(returns)} vs c++ {row['sharpe']}")
		elif abs(armDaily["pnl"].sum() - row["pnl"]) > 1e-6:
			problems.append(f"{row['arm']} {row['period']}: P&L {armDaily['pnl'].sum()} vs c++ {row['pnl']}")
	for arm, armDaily in daily.groupby("arm"):
		armTrades = trades[trades["arm"] == arm]
		#profit of each day has to come from a trade
		gross = tradeDays[tradeDays["arm"] == arm]["pnl"].sum()
		if abs(gross - armTrades["grossPnl"].astype(float).sum()) > 1e-6:
			problems.append(f"{arm}: per-trade daily P&L sums to {gross} but the trade list says {armTrades['grossPnl'].astype(float).sum()}")
		if abs(armDaily["pnl"].sum() - armTrades["netPnl"].astype(float).sum()) > 1e-6:
			problems.append(f"{arm}: daily P&L {armDaily['pnl'].sum()} vs trades {armTrades['netPnl'].astype(float).sum()}")
		if (abs(armDaily["pnl"].sum() - (gross - armDaily["cost"].sum() - armDaily["borrow"].sum())) > 1e-6):
			problems.append(f"{arm}: daily P&L is not gross - costs - borrow")
	return problems

def blockIndices(nDays, blockLength, chunkSize, rng):
	#picks random blocks of days
	nBlocks = int(np.ceil(nDays / blockLength))
	starts = rng.integers(0, nDays, size=(chunkSize, nBlocks))
	indices = ((starts[:, :, None] + np.arange(blockLength)[None, None, :]) % nDays) #every day in each block

	return indices.reshape(chunkSize, -1)[:, :nDays] # Cut off extra days


def pairedBootstrap(returnsByArm, blockLength, nResamples, rng):
	#uses the same days for every arm -> they can be compared
	arms = list(returnsByArm)
	stack = np.vstack([returnsByArm[arm] for arm in arms]) # row for each arm
	nDays = stack.shape[1]
	sharpesByArm = {arm: [] for arm in arms}
	
	for start in range(0, nResamples, 250): #250 at a time-> it doesn't use too much memory
		chunkSize = min(250, nResamples - start)
		indices = blockIndices(nDays, blockLength, chunkSize, rng)
		sample = stack[:, indices] #arms x shuffles x days
		mean = sample.mean(axis=2) #1 for each arm + shuffle
		sd = sample.std(axis=2, ddof=1)
		sharpe = np.where(sd > 0, mean / np.where(sd > 0, sd, 1.0), 0.0) * np.sqrt(TRADING_DAYS) #same as portfolioSharpe but all at once
		
		for k, arm in enumerate(arms):
			sharpesByArm[arm].append(sharpe[k])
	return {arm: np.concatenate(chunks) for arm, chunks in sharpesByArm.items()} #arm-> all its Sharpes 

PERIOD_NAMES = {
	"development": "development",
	"design": "design windows",
	"validation": "validation", #Name in a file ->name shown
	"holdout": "HOLD-OUT",
	"oos": "out of sample",
	"full": "full record",
}


def periodsOf(dates, summary):
	#gets each date range C++ used
	periods = []
	firstArmRows = summary[summary["arm"] == summary["arm"].iloc[0]] #same for every arm so just use the 1st

	for _, row in firstArmRows.iterrows():
		mask = (dates >= row["from"]) & (dates <= row["until"])
		name = f"{PERIOD_NAMES.get(row['period'], row['period'])} {row['from'][:4]}-{row['until'][:4]}" #1st 4 letters = year
		periods.append((name, mask))
	return periods

def runPortfolioBootstrap(daily, summary, capital, blockLengths, nResamples, seed):
	#test 4 -> how sure can we be of each arm's Sharpe + gap between 2 arms
	wide = daily.pivot(index="date", columns="arm", values="pnl").sort_index() #row for each date, column for each arm
	dates = wide.index.to_numpy()
	arms = [arm for arm in ARM_NAMES if arm in wide.columns] #only arms that were run
	rows, differenceRows = [], []
	for periodName, mask in periodsOf(dates, summary):
		returnsByArm = {arm: wide[arm].to_numpy()[mask] / capital for arm in arms}
		nDays = int(mask.sum())
		for blockLength in blockLengths:
			#own random numbers for each -> changing 1 doesnt change rest
			rng = np.random.default_rng([seed, 4, len(rows), blockLength]) #Numbers used to start it
			bootSharpes = pairedBootstrap(returnsByArm, blockLength, nResamples, rng)
			
			for arm in arms:
				real = portfolioSharpe(returnsByArm[arm])
				rows.append(
					{
						"period": periodName,
						"block": blockLength,
						"arm": arm,
						"days": nDays,
						"sharpe": real,
						"loSE": loSE(real, nDays),
						"bootSE": bootSharpes[arm].std(
							ddof=1
						), #loSE = formula, bootSE = from shuffling
						"lo": np.percentile(bootSharpes[arm], 2.5),
						"hi": np.percentile(bootSharpes[arm], 97.5),
						"probAbove0": (bootSharpes[arm] > 0).mean(),
					}
				)
			for arm, other in DIFFERENCES:
				if arm not in arms or other not in arms:
					continue #dont have both
				bootDifference = (bootSharpes[arm] - bootSharpes[other]) #same days in both so can take away
				real = portfolioSharpe(returnsByArm[arm]) - portfolioSharpe(returnsByArm[other])
				differenceRows.append(
					{
						"period": periodName,
						"block": blockLength,
						"a": arm,
						"b": other,
						"difference": real,
						"lo": np.percentile(bootDifference, 2.5),
						"hi": np.percentile(bootDifference, 97.5),
						"probAbove0": (bootDifference > 0).mean(),
						"correlation": np.corrcoef(
							returnsByArm[arm], returnsByArm[other]
						)[0, 1],
					}
				) #How alike the 2 arms are
	return pd.DataFrame(rows), pd.DataFrame(differenceRows)
	
def runClusterNull(daily, trades, tradeDays, summary, capital, nSimulations, seed):
	#Test 5-> flips the direction of random groups of trades. if these do just as well then there's no skill
	from scipy import sparse #only needed here

	rows = []
	
	for arm, armDaily in daily.groupby("arm"):
		armDaily = armDaily.sort_values("date")
		dates = armDaily["date"].to_numpy()
		dayIndex = {date: i for i, date in enumerate(dates)}
		armTrades = trades[trades["arm"] == arm]
		if len(armTrades) < MIN_TRADES:
			continue #too few trades dont mean anything
		week = pd.to_datetime(armTrades["entryDate"]).dt.strftime("%G-%V") #year + week
		clusterKey = (armTrades["group"] + "|" + week).to_numpy() #same type of company + same week -> flipped together
		clusterIds, clusterOf = np.unique(clusterKey, return_inverse=True)  #group each trade's in
		clusterOfTrade = dict(zip(armTrades["id"].to_numpy(), clusterOf))

		armTradeDays = tradeDays[tradeDays["arm"] == arm]
		clusterMatrix = sparse.csr_matrix(
			(
				armTradeDays["pnl"].to_numpy(),
				(
					armTradeDays["date"].map(dayIndex).to_numpy(),
					armTradeDays["id"].map(clusterOfTrade).to_numpy(),
				),
			),
			shape=(len(dates), len(clusterIds)),
		) #profit of each group on each day
		fixedCosts = (armDaily["cost"].to_numpy() + armDaily["borrow"].to_numpy())  #costs stay the same either way
		realPnl = armDaily["pnl"].to_numpy()
		rebuilt = (np.asarray(clusterMatrix.sum(axis=1)).ravel() - fixedCosts) #no flips has to give the real profit back 
		
		if np.abs(rebuilt - realPnl).max() > 1e-6:
			raise RuntimeError(f"{arm}: the cluster matrix does not rebuild the daily P&L")
		
		
		for periodName, mask in periodsOf(dates, summary):
			rng = np.random.default_rng([seed, 5, len(rows)]) #own random numbers for each
			realSharpe = portfolioSharpe(realPnl[mask] / capital)
			periodMatrix = clusterMatrix[mask]
			periodFixedCosts = fixedCosts[mask]
			nullSharpes = []
			for start in range(0, nSimulations, 500): #500 at a time-> it doesn't use too much memory
				chunkSize = min(500, nSimulations - start)
				signs = rng.choice([-1.0, 1.0], size=(len(clusterIds), chunkSize)) #50/50 flip or not
				book = ((periodMatrix @ signs - periodFixedCosts[:, None]) / capital) #flipped profit - costs
				sd = book.std(axis=0, ddof=1)
				nullSharpes.append(np.where(sd > 0, book.mean(axis=0) / np.where(sd > 0, sd, 1.0), 0.0) * np.sqrt(TRADING_DAYS)) #Sharpe of each 1
			nullSharpes = np.concatenate(nullSharpes)
			rows.append(
				{
					"period": periodName,
					"arm": arm,
					"trades": len(armTrades),
					"clusters": len(clusterIds),
					"sharpe": realSharpe,
					"nullMean": nullSharpes.mean(),
					"nullLo": np.percentile(nullSharpes, 2.5),
					"nullHi": np.percentile(nullSharpes, 97.5),
					"pValue": (np.sum(nullSharpes >= realSharpe) + 1)
					/ (nSimulations + 1),
				}
			) #+1 as real 1 counts too
	return pd.DataFrame(rows)

def runMarketExposure(daily, market, summary, capital):
	#test 6-> checks profit isn't just from market going up
	spy = market.set_index("date")["spy"]
	spyReturns = spy.pct_change()  # change each day
	rows = []
	for arm, armDaily in daily.groupby("arm"):
		armDaily = armDaily.sort_values("date").set_index("date")
		returns = armDaily["pnl"] / capital
		both = pd.concat([returns, spyReturns], axis=1, keys=["r", "spy"]).dropna() #only days in both
		for periodName, mask in periodsOf(both.index.to_numpy(), summary):
			x, y = (both["spy"].to_numpy()[mask], both["r"].to_numpy()[mask]) # x = market, y = us
			beta = np.cov(y, x, ddof=1)[0, 1] / x.var(ddof=1) #how much we move w/the market
			rows.append({"period": periodName, "arm": arm, "beta": beta, "correlation": np.corrcoef(x, y)[0, 1], "sharpe": portfolioSharpe(y), "sharpeHedged": portfolioSharpe(y - beta * x)}) #takes market's part off
	return pd.DataFrame(rows)
	
def mainPortfolio(args):
	prefix = args.portfolio
	daily, trades, summary, tradeDays, market = loadPortfolio(prefix)
	capital = float(summary["capital"].iloc[0]) #Never changes
	armLabel = lambda arm: (f"{ARM_NAMES.get(arm, arm):<3}{arm}") # short name then full name

	print("=== check: python rebuilds the c++ portfolio numbers from the exported files ===")
	problems = verifyPortfolio(daily, trades, summary, tradeDays)
	if problems:
		sys.exit("python does not match c++ -> stopping, results would not be trustworthy:\n  " + "\n  ".join(problems))
	print(f"  OK ({summary['arm'].nunique()} arms: sharpe, P&L and day count per period, and daily P&L = trades = gross - costs - borrow)")
	
	blockLengths = ([args.pblock, 21, 126] if args.pblock not in (21, 126) else [args.pblock] + [block for block in (21, 63, 126) if block != args.pblock])  #main block size + 2 others
	print(f"\n=== test 4: block bootstrap of the portfolio's daily returns ({args.boot} resamples, {args.pblock}-day blocks) ===")
	bootTable, differenceTable = runPortfolioBootstrap(daily, summary, capital, blockLengths, args.boot, args.seed)
	bootTable.to_csv(prefix + "_mc_bootstrap.csv", index=False)
	differenceTable.to_csv(prefix + "_mc_differences.csv", index=False)
	mainRows = bootTable[bootTable["block"] == args.pblock]
	for period in mainRows["period"].unique():
		print(f"{period}:")
		print(f"  {'arm':<24} {'sharpe':>7} {'95% interval':>17} {'boot SE':>8} {'Lo SE':>6} {'P(>0)':>6}")
		for _, row in mainRows[mainRows["period"] == period].iterrows():
			print(f"  {armLabel(row['arm']):<24} {row['sharpe']:7.2f} [{row['lo']:6.2f}, {row['hi']:6.2f}] {row['bootSE']:8.2f} {row['loSE']:6.2f} {row['probAbove0']:6.0%}")
	print("differences between arms (same resampled days for both):")
	print(f"  {'period':<26} {'a minus b':<12} {'difference':>10} {'95% interval':>17} {'P(>0)':>6} {'corr':>5}")
	
	for _, row in differenceTable[differenceTable["block"] == args.pblock].iterrows():
		name = f"{ARM_NAMES[row['a']]} - {ARM_NAMES[row['b']]}"
		print(f"  {row['period']:<26} {name:<12} {row['difference']:10.2f} [{row['lo']:6.2f}, {row['hi']:6.2f}] {row['probAbove0']:6.0%} {row['correlation']:5.2f}")
	otherBlocks = [block for block in blockLengths if block != args.pblock]
	lastPeriod = bootTable["period"].iloc[-1] #last date range
	print(f"block length sensitivity, {lastPeriod}, interval for each arm ({', '.join(str(block) for block in otherBlocks)}-day blocks):")
	
	for _, row in bootTable[(bootTable["period"] == lastPeriod) & (bootTable["block"] != args.pblock)].iterrows():
		print(f"  {armLabel(row['arm']):<24} {int(row['block']):>4}-day blocks  [{row['lo']:6.2f}, {row['hi']:6.2f}]")
	

	print(f"\n=== test 5: cluster sign-flip null test ({args.pnull} random books per arm) ===")
	print("every trade keeps its pair, dates, size and costs -> only the direction is random, flipped for a whole")
	print("sub-industry-week at a time. p = share of random books with a sharpe at least as high as the real one")
	nullTable = runClusterNull(daily, trades, tradeDays, summary, capital, args.pnull, args.seed)
	nullTable.to_csv(prefix + "_mc_null.csv", index=False)
	print(f"  {'period':<26} {'arm':<24} {'trades':>7} {'clusters':>8} {'sharpe':>7} {'random: mean':>13} {'95% range':>17} {'p-value':>8}")
	for _, row in nullTable.iterrows():
		print(f"  {row['period']:<26} {armLabel(row['arm']):<24} {row['trades']:7d} {row['clusters']:8d} {row['sharpe']:7.2f} {row['nullMean']:13.2f}" f" [{row['nullLo']:6.2f}, {row['nullHi']:6.2f}] {row['pValue']:8.4f}")
	
	if market is not None:
		print("\n=== test 6: market exposure (beta to SPY, and the sharpe with that exposure hedged out) ===")
		exposure = runMarketExposure(daily, market, summary, capital)
		exposure.to_csv(prefix + "_mc_market.csv", index=False)
		print(f"  {'period':<26} {'arm':<24} {'beta':>7} {'corr':>6} {'sharpe':>7} {'hedged':>7}")
		
		for _, row in exposure.iterrows():
			print(f"  {row['period']:<26} {armLabel(row['arm']):<24} {row['beta']:7.3f} {row['correlation']:6.2f} {row['sharpe']:7.2f} {row['sharpeHedged']:7.2f}")
	print(f"\nsaved: {prefix}_mc_bootstrap.csv, _mc_differences.csv, _mc_null.csv" + (", _mc_market.csv" if market is not None else ""))

#
# Main
#

	
def main():
	parser = argparse.ArgumentParser(description="monte carlo tests for the pairs backtester")
	parser.add_argument("--binary", default=os.path.join("build", "BackTester"), help="path to the built c++ program")
	parser.add_argument("--boot", type=int, default=10000, help="bootstrap resamples (test 1)")
	parser.add_argument("--block", type=int, default=20, help="bootstrap block length in days (test 1)")
	parser.add_argument("--null", type=int, default=5000, help="random strategies (test 2)")
	parser.add_argument("--paths", type=int, default=100, help="synthetic pairs per half-life (test 3)")
	parser.add_argument("--seed", type=int, default=20261009, help="fixed seed -> every number is reproducible")
	parser.add_argument("--old-data", action="store_true", help="tests 1-3 on the original hand-downloaded files (missing dividend adjustments from 2023)")
	parser.add_argument("--unseal-holdout", action="store_true", help="tests 1-3: let the export read bulk-data prices after 2022-12-31 (the binary logs it)")
	parser.add_argument("--portfolio", default="", help="output prefix of a 'BackTester walkforward' run -> tests 4-6 instead of 1-3")
	parser.add_argument("--pblock", type=int, default=63, help="portfolio bootstrap block length in days (test 4)")
	parser.add_argument("--pnull", type=int, default=10000, help="random books per arm (test 5)")
	args = parser.parse_args()
	
	
	os.chdir(PROJECT) #run from project folder
	if args.portfolio:
		mainPortfolio(args)
		return
	binary = os.path.abspath(args.binary) # done after -> paths start in project folder
	if not os.path.exists(binary):
		sys.exit(f"cant find the c++ program at {binary} -> build it first: cmake -B build && cmake --build build")
	
	#own random numbers for each test -> changing 1 doesn't change the rest
	rngBootstrap = np.random.default_rng([args.seed, 1])
	rngNull = np.random.default_rng([args.seed, 2])
	rngSynthetic = np.random.default_rng([args.seed, 3])
	
	print("=== exporting runs from c++ ===")
	exportArgs = (["export"] + (["--old-data"] if args.old_data else []) + (["--unseal-holdout"] if args.unseal_holdout else []))
	print(runBinary(binary, exportArgs), end="")
	
	print("\n=== check: python rebuilds every c++ number from the exported data ===")
	loaded = {}
	for name, kind in RUNS:
		daily, trades, params = loadRun(name)
		problems = verifyRun(name, daily, trades, params)

		if problems:
			sys.exit(f"{name}: python does not match c++ -> stopping, results would not be trustworthy:\n  " + "\n  ".join(problems))
		print(f"  {name:11s} OK ({len(trades)} trades: P&L, costs, sharpe, drawdown all match)" f"   data {daily['date'].iloc[0]} to {daily['date'].iloc[-1]}")
		loaded[name] = (daily, trades, params, kind)

	print(f"\n=== test 1: block bootstrap ({args.boot} resamples, {args.block}-day blocks), trading from 2020 to the end of each run's data ===")
	print(f"{'run':11s} {'kind':24s} {'sharpe':>7s} {'95% range':>17s} {'P(>0)':>6s} {'net $':>8s} {'95% range':>17s} {'maxDD $':>8s} {'95% range':>15s}")
	bootRows = []
	for name, (daily, trades, params, kind) in loaded.items():
		if len(trades) < MIN_TRADES:
			print(f"{name:11s} {kind:24s} skipped -> only {len(trades)} trades, too few to resample")
			continue
		bootResult = runBootstrap(daily, trades, args.block, args.boot, rngBootstrap)
		bootRows.append({"run": name, **bootResult})
		print(
			f"{name:11s} {kind:24s} {bootResult['sharpe']:7.2f} [{bootResult['sharpeLo']:6.2f}, {bootResult['sharpeHi']:6.2f}] {bootResult['probSharpeAbove0']:6.0%}"
			f" {bootResult['net']:8.0f} [{bootResult['netLo']:6.0f}, {bootResult['netHi']:6.0f}] {bootResult['maxDD']:8.0f} [{bootResult['maxDDLo']:5.0f}, {bootResult['maxDDHi']:5.0f}]"
		)
	pd.DataFrame(bootRows).to_csv(os.path.join(OUT_FOLDER, "test1_bootstrap.csv"), index=False)
	

	print(f"\n=== test 2: random entry null test ({args.null} random strategies per run) ===")
	print("same trade count, holding periods, sizing, costs and gate-allowed days -> only WHEN and WHICH WAY are random")
	print(f"{'run':11s} {'kind':24s} {'real net $':>10s} {'random: mean':>13s} {'95% range':>18s} {'p-value':>8s}  verdict")
	nullRows = []
	
	for name, (daily, trades, params, kind) in loaded.items():
		if len(trades) < MIN_TRADES:
			print(f"{name:11s} {kind:24s} skipped -> only {len(trades)} trades, too few to test")
			continue
		nullResult = runNullTest(daily, trades, params, args.null, rngNull)
		nullRows.append({"run": name, **nullResult})
		verdict = ("beats random timing" if nullResult["pValue"] < 0.05 else "no better than random") #in top 5% of random ones ->there's probably some skill
		print(f"{name:11s} {kind:24s} {nullResult['realNet']:10.0f} {nullResult['nullMean']:13.0f} [{nullResult['nullLo']:7.0f}, {nullResult['nullHi']:7.0f}] {nullResult['pValue']:8.3f}  {verdict}")
	pd.DataFrame(nullRows).to_csv(os.path.join(OUT_FOLDER, "test2_null.csv"), index=False)
	
	halfLives = [2, 5, 10, 20, 40, None] #days (None = never comes back)
	print(f"\n=== test 3: synthetic paths ({args.paths} pairs per half-life, final design, full 10 years) ===")
	allResults, generatorChecks = runSynthetic(binary, halfLives, args.paths, rngSynthetic)
	print("  generator check (half-life built -> median fitted): " + ", ".join(f"{built} -> {fitted:.1f}" for built, fitted in generatorChecks))
	summary = summariseSynthetic(allResults, halfLives)
	allResults.to_csv(os.path.join(OUT_FOLDER, "test3_all_paths.csv"), index=False)
	summary.to_csv(os.path.join(OUT_FOLDER, "test3_edge_vs_halflife.csv"), index=False)
	print(f"\n{'half-life':>9s} {str(MIN_TRADES) + '+ trd':>7s} {'trades':>7s} {'coint%':>7s} {'net $ mean':>11s} {'95% range':>19s} {'sharpe':>7s} {'95% range':>17s} {'P(>0)':>6s}")
	for _, row in summary.iterrows():
		print(
			f"{row['halfLife']:>9s} {row['pathsTraded']:4d}/{row['paths']:<3d} {row['avgTrades']:6.1f} {row['cointegratedShare']:7.0%}"
			f" {row['netMean']:11.0f} [{row['netLo']:7.0f}, {row['netHi']:7.0f}] {row['sharpeMean']:7.2f}"
			f" [{row['sharpeLo']:6.2f}, {row['sharpeHi']:6.2f}] {row['probSharpeAbove0']:6.0%}"
		)
	plotPath = os.path.join(OUT_FOLDER, "test3_edge_vs_halflife.png")
	plotSynthetic(summary, plotPath)
	print(f"\nsaved: {OUT_FOLDER}/ (test1_bootstrap.csv, test2_null.csv, test3_*.csv, test3_edge_vs_halflife.png)")

if __name__ == "__main__":
	main()

