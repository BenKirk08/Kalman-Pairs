#include "Signals.h"
#include "Kalman.h"

#include <cmath>
#include <cstddef>
#include <iomanip>
#include <limits>
#include <vector>
#include <iostream>

//Works out z of every day
std::vector<double> rollingZScore(const std::vector<double>& spread, size_t window, std::vector<double>* meanOut, std::vector<double>* sdOut) {
	//starts as NaN-> 1st few days never get a z
	std::vector<double> z(spread.size(), std::numeric_limits<double>::quiet_NaN());
	if (meanOut) {
		meanOut->assign(spread.size(), std::numeric_limits<double>::quiet_NaN());
	}
	
	if (sdOut) {
		sdOut->assign(spread.size(), std::numeric_limits<double>::quiet_NaN());
	}
	
	for (size_t day = window; day < spread.size(); day++) {  // every day w/a full window b4 it
		//mean of every day in a window-> today isn't included
		double mean = 0;
		for (size_t index = (day - window); index < day; index++) 
		{
			mean += spread[index];
		}
		
		mean /= (double)window;
		
		
		//variance of the whole window -> n not n-1
		double variance = 0;
		for (size_t index = (day - window); index < day; index++) { //(x - mean)^2 / n
			variance += ((spread[index] - mean) * (spread[index] - mean));
		}
		variance /= (double)window;
		double deviation = std::sqrt(variance);
		
		//no. of sds away from normal
		z[day] = (spread[day] - mean) / deviation;
		if (meanOut) { //keep mean + sd used for this z
			(*meanOut)[day] = mean;
		}
		if (sdOut) 
		{
			(*sdOut)[day] = deviation;
		}
	}
	
	return z;
}

//prints how often spread was far from normal
void outputZScoreResults(const std::vector<double>& z, const KalmanOutput& kalman) {
	size_t stretchedDays = 0;
	size_t validDays = 0;
	double zMax = 0;
	std::string zMaxDate;
	for (size_t index = 0; index < z.size(); index++) {
		if (!std::isnan(z[index])) {
			validDays += 1;
			if (std::abs(z[index]) > 2.0) 
			{
				stretchedDays += 1;
				
			}
			if (std::abs(z[index]) > std::abs(zMax)) {  //bigger either side but keep sign
				zMax = z[index];
				
				zMaxDate = kalman.dates[index];
			}
			
		}
	}
	
	std::cout << "\n<------Z-Scores (how stretched the spread is)------>\n" << std::fixed << std::setprecision(1);
	std::cout << "days with |z|>2: " << stretchedDays << " / " << validDays;
	std::cout << " (" << (100.0 * (double)stretchedDays / (double)validDays) << "%)\n";
	std::cout << std::setprecision(2) << "most extreme z = " << zMax << " on " << zMaxDate << "\n";
	std::cout << std::defaultfloat << std::setprecision(6); //put number format back to normal
}

//fits a straight line to find how fast a spread reverts
OUResult fitOU(const std::vector<double> &spread, size_t start, size_t end) {
	//sums for a straight line fit->x is yesterday, y is change since
	double count = 0;
	double sumX = 0;
	double sumY = 0;
	double sumXX = 0;
	double sumXY = 0;
	
	for (size_t day = start + 1; day < end; day++) 
	{
		double yesterday = spread[day - 1];
		double change = spread[day] - yesterday;
		
		count += 1;
		sumX += yesterday;
		sumY += change;
		sumXX += yesterday * yesterday;
		sumXY += yesterday * change;
		
	}
	
	//slope of line-> below 0 means it pulls back
	OUResult result {};
	result.slope = (count * sumXY - sumX * sumY) / (count * sumXX - sumX * sumX);
	
	if (result.slope >= 0.0) {
		//there isn't a pull back to normal-> can't trade it
		result.meanReverting = false;
		
		
		//-1-> never  comes back
		result.halfLife = -1.0;
	}
	else if (result.slope <= -1.0) { //log would fail
		result.meanReverting = true; //goes past its mean every day
		result.halfLife = 0.0; //reverts in under 1 day
	}
	else {

		result.meanReverting = true;
		result.halfLife = -std::log(2.0) / std::log(1.0 + result.slope); //Ln(2) / speed
	}
	return result;
	
}

//prints the half-life of a spread
void outputOUResults(const OUResult& ou) {
	std::cout << "\n<------Mean Reversion (OU)------>\n" << std::fixed << std::setprecision(3);
	std::cout << "OU slope = " << ou.slope;
	std::cout << "   half-life = " << std::setprecision(2) << ou.halfLife << " days";
	
	if (ou.meanReverting) {
		std::cout << "   mean-reverting: yes\n";
		
	}
	else 
	{
		std::cout << "   mean-reverting: no\n";
	}
	
	std::cout << std::defaultfloat << std::setprecision(6);//put number format back to normal
}


//Half-life for each day using that day's alpha + beta
std::vector<double> rollingFrozenHalfLife(const std::vector<AlignedBar>& bars, const KalmanOutput& kalman, size_t window) 
{
	size_t totalDays = kalman.spread.size();
	std::vector<double> halfLife(totalDays, std::numeric_limits<double>::quiet_NaN()); //NaN -> not enough days yet
	
	
	//reused each day so isn't made again
	std::vector<double> frozenSpread(window);
	
	for (size_t day = window; day < totalDays; day++) {
		
		//relationship that a trade opened today would keep
		double alpha0 = kalman.alphaPrior[day];
		double beta0 = kalman.betaPrior[day];
		
		for (size_t index = 0; index < window; index++) { //Spread at index belongs to bar index+1
			const AlignedBar& bar = bars[day - window + index + 1];
			
			//same alpha + beta for the whole window
			frozenSpread[index] = bar.lnCloseA - (alpha0 + beta0 * bar.lnCloseB);
		}
		
		//speed this spread's been reverting lately
		halfLife[day] = fitOU(frozenSpread, 0, window).halfLife;
	}
	return halfLife;
}

