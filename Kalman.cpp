#include "Kalman.h"
#include "Matrix.h"

#include <cmath>
#include <cstddef>
#include <iomanip>
#include <iostream>
#include <limits>

//creates a filter from the 1st day of prices
KalmanFilter initialiseKalman(const AlignedBar& firstBar, const KalmanParams& params) {
	return (initialiseKalman(firstBar.lnCloseA, firstBar.lnCloseB, params));
}

//creates a filter from 2 log prices instead
KalmanFilter initialiseKalman(double lnCloseA,double lnCloseB, const KalmanParams& params) {
	KalmanFilter filter;
	
	//Start w/beta as 1 + alpha as gap between them
	filter.x = {lnCloseA - lnCloseB, 1.0};
	
	// not very sure about either
	filter.P = {{{0.01, 0}, {0, 0.01}}};
	filter.Q = params.Q;
	filter.R = params.R; //starting guess
	filter.adaptiveR = params.adaptiveR;
	filter.lambda = params.lambda;
	filter.minR = params.minR;
	filter.warmUp = params.warmUp;
	filter.stepsSeen = 0;
	
	
	//Starts at R instead of 0
	filter.avgSqSurprise = params.R;
	return filter;
}

//a single day of the filter-> predict then update
KalmanStepResult kalmanStep(KalmanFilter& filter, const AlignedBar& bar) {
	return kalmanStep(filter, bar.lnCloseA, bar.lnCloseB);
}

// 1 day of the filter from log prices
KalmanStepResult kalmanStep(KalmanFilter& filter, double lnCloseA, double lnCloseB) {
	
	KalmanStepResult result;
	result.betaPrior = filter.x[1]; //save b4 it changes
	
	
	//1 -> predict: only uncertainty grows
	filter.P[0][0] += filter.Q;
	filter.P[1][1] += filter.Q;
	
	// 2-> compare: above 0 means A is expensive against B
	double surprise = lnCloseA - (filter.x[0] + filter.x[1] * lnCloseB); //actual A - expected A
	
	//3 -> gain: how much to trust today's surprise
	double S = filter.P[0][0] + lnCloseB * (filter.P[0][1] + filter.P[1][0]) + lnCloseB * lnCloseB * filter.P[1][1] + filter.R;
	Vec2 gain = {(filter.P[0][0] + lnCloseB * filter.P[0][1]) / S, (filter.P[1][0] + lnCloseB * filter.P[1][1]) / S};
	
	//4 -> update alpha + beta, then uncertainty shrinks
	filter.x[0] += gain[0] * surprise;
	
	filter.x[1] += gain[1] * surprise;
	Mat2 identityMinusKH = {{{1.0 - gain[0], -gain[0] * lnCloseB},
			{-gain[1], 1.0 - gain[1] * lnCloseB}}};
	filter.P = multiply(identityMinusKH, filter.P);
	
	result.innovation = surprise;
	result.S = S;
	
	// 5 ->adapt R last so only tomorrow's affected
	if (filter.adaptiveR) { //average surprise^2 should equal S -> so R is what's left over
		filter.stepsSeen += 1;
		
		

		//average surprise^2 itself as its never negative
		filter.avgSqSurprise = filter.lambda * filter.avgSqSurprise + (1.0 - filter.lambda) * surprise * surprise; //1 day on its own is too noisy
		

		//P starts as a guess so leave R alone until it settles
		if (filter.stepsSeen > filter.warmUp) {
			double fromUncertainty = S - filter.R; //part of S thats from being unsure of alpha + beta
			double newR = filter.avgSqSurprise - fromUncertainty; //whats left must be  noise
			
			if (newR < filter.minR) { //Dont let R go below its minimum
				filter.R = filter.minR;
			}
			else {
				filter.R = newR;
			}
			
		}
	}
	
	return result;
}

//runs filter over every day of a pair
KalmanOutput runKalman(const std::vector<AlignedBar>& bars, const KalmanParams& params) 
{
	KalmanOutput output;
	KalmanFilter filter = initialiseKalman(bars[0], params);
	
	for (size_t day = 1; day < bars.size(); day++) { //1st day only sets up the filter
		double betaPrior = filter.x[1];
		double alphaPrior = filter.x[0];
		double rUsed = filter.R; //save b4 step changes it for tomorrow
		
		KalmanStepResult step = kalmanStep(filter, bars[day]);
		output.dates.push_back(bars[day].date);
		output.betaPrior.push_back(betaPrior);
		output.alphaPrior.push_back(alphaPrior);
		
		//Beta after today's update
		output.beta.push_back(filter.x[1]);
		output.spread.push_back(step.innovation);
		
		//needed to check filter later
		output.S.push_back(step.S);
		output.R.push_back(rUsed);

		if (rUsed <= params.minR) {  // R was stuck at minimum today
			output.daysAtFloor += 1;
		}
		
	}
	return output;
	
}


//Prints how beta changed over time + range of R
void outputKalmanResults(const KalmanOutput& kalman) {
	std::cout << "\n<------Kalman Filter (hedge ratio, one line per year)------>\n" << std::fixed;

	for (size_t index = 0; index < kalman.beta.size(); index += 250) { //about 1 line per year
		std::cout << kalman.dates[index] << "  beta = " << std::setprecision(3) << kalman.beta[index];
		std::cout << "  spread = " << std::setprecision(4) << kalman.spread[index] << "\n";
		
	}
	
	double betaMin = 1e9;
	double betaMax = -1e9;
	for (double beta : kalman.beta) { //finds the smallest + biggest
		if (beta < betaMin) {
			betaMin = beta;
		}
		if (beta > betaMax) {
			betaMax = beta;
		}
	}
	
	std::cout << std::setprecision(3) << "beta range: [" << betaMin << ", " << betaMax << "]\n";

	double rMin = 1e9;
	double rMax = -1e9;
	for (double thisRValue : kalman.R)
	{
		if (thisRValue < rMin) {
			rMin = thisRValue;
		}
		if (thisRValue > rMax)
		{
			rMax = thisRValue;
		}
	}
	
	std::cout << std::scientific << std::setprecision(1); //R's tiny so show as 1.0e-04
	std::cout << "R range: [" << rMin << ", " << rMax << "]   days at floor: " << kalman.daysAtFloor;
	std::cout << std::fixed << " (" << 100.0 * (double)kalman.daysAtFloor / (double)kalman.R.size() << "%)\n";
	std::cout << std::defaultfloat << std::setprecision(6); //put number format back to normal
	
}

//average of surprise^2 / S ->  should be about 1
double computeNIS(const KalmanOutput& kalman, size_t start, size_t end) {
	if (end > kalman.spread.size())
	{
		end = kalman.spread.size();
	}
	if (start >= end) { //no days in a range 
		return 0.0;
	}
	double sum = 0;
	size_t count = 0;
	for (size_t index = start; index < end; index++) 
	{
		if (!(kalman.S[index] <= 0.0)) { //must be positive to divide by it 
			sum += (kalman.spread[index] * kalman.spread[index]) / kalman.S[index];
			count += 1;
		} 
	}
	if (count) {
		return sum / (double)count;
	}
	return 0.0;
}

//how likely surprises were ->small + honest forecasts score highest
double kalmanLogLikelihood(const KalmanOutput& kalman, size_t start, size_t end) {
	double badFit = -std::numeric_limits<double>::infinity(); //never gets chosen
	if (kalman.S.size() != kalman.spread.size()) { //S  wasn't saved
		return badFit;
	}
	if (end > kalman.spread.size()) 
	{
		end = kalman.spread.size();
	}
	if (start >= end) {
		return badFit;
	} 
	
	double ln2Pi = std::log(2.0 * 3.14159265358979323846); //part of normal distribution formula 
	double sum = 0;
	size_t count = 0;
	
	for (size_t index = start; index < end; index++) {
		if (!(kalman.S[index] <= 0.0)) { //Can't take log of 0/negative
			//Log of how likely this day's surprise was
			sum += -0.5 * (ln2Pi + std::log(kalman.S[index]) + (kalman.spread[index] * kalman.spread[index]) / kalman.S[index]);
			count += 1;
		}
	}
	if (count) {
		return sum / (double)count;
	}

	//per day so different lengths can be compared
	return badFit;
}

//95% of time a good filter's within this of 1
double nisBand(size_t count) 
{
	if (count) {
		return (1.96 * std::sqrt(2.0 / double(count)));
	}
	
	//no days  ->can't divide by 0
	return 0.0;
}
	
//prints if the filter's too confident / too cautious
void outputNISResults(const KalmanOutput& kalman, size_t start, size_t end) {
	if (end > kalman.spread.size()) {
		end = kalman.spread.size();
	}
	size_t count = 0;

	if (end > start) { // Size_t can't go negative
		count = end - start;
		
	}
	double nis = computeNIS(kalman, start, end);
	double band = nisBand(count);

	std::cout << "\n<------Filter Consistency (NIS, should be ~1)------>\n" << std::fixed << std::setprecision(3);
	std::cout << "NIS = " << nis << " over " << count << " days";
	std::cout << "   95% band [" << (1.0 - band) << ", " << (1.0 + band) << "]\n";
	std::cout << std::defaultfloat << std::setprecision(6); //put number format back to normal
	
	if (nis > 1.0 + band) {
		std::cout << "  -> OVER CONFIDENT: surprises exceed the filter's forecast. R and/or Q too small so the filter under reacts.\n";
	}
	else if (nis < 1.0 - band) { 
		std::cout << "  -> OVER CAUTIOUS: surprises smaller than forecast. R and/or Q too large so beta will be stale.\n";
	}
	else {
		std::cout << "  -> well specified.\n";
	}

}

