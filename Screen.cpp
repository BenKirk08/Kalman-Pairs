#include "Screen.h"

#include <cmath>

//fits a straight line to a set of points (least squares)
OlsFit olsFit(const double* y, const double* x, size_t count) 
{
	OlsFit fit;
	if (count < 3) 
	{
		return fit;
	}
	
	//take means off 1st-> keeps numbers small so less rounding error
	double meanX = 0;
	double meanY = 0;
	
	for (size_t index = 0; index < count; index++) 
	{
		meanX += x[index];
		meanY += y[index];
	}
	
	meanX /= (double)count;
	meanY /= (double)count;
	double sxx = 0;
	double sxy = 0;
	for (size_t index = 0; index < count; index++) {
		double dx = x[index] - meanX;
		
		sxx += dx * dx;
		sxy += dx * (y[index] - meanY);
	}
	if (!(sxx > 0.0)) { //x never changed ->no slope
		return fit;
	}
	// slope of line
	fit.beta = sxy / sxx;
	fit.alpha = meanY - fit.beta * meanX;// line goes through both means
	double sumSquares = 0;
	for (size_t index = 0; index < count; index++) {
		double residual = y[index] - (fit.alpha + fit.beta * x[index]);
		sumSquares += residual * residual;
	}
	fit.residualSd = std::sqrt(sumSquares / (double)count);
	return fit;
}
	
//runs all of the checks on  a pair
PairScreen screenPair(const double* lnA, const double* lnB, size_t count, double minHalfLife, double maxHalfLife, std::vector<double>& scratch) {
	PairScreen screen;
	
	if (count < 30) { //Too few days to test
		return screen;
	} 
	
	screen.johansen = johansenExact(lnA, lnB,count);
	screen.ols = olsFit(lnA, lnB, count);
	scratch.resize(count);
	
	for (size_t index = 0; index < count; index++) { //works out the gap from this line for every day
		scratch[index] = lnA[index] - (screen.ols.alpha + screen.ols.beta * lnB[index]);
	}
	screen.residualOU = fitOU(scratch, 0, count);
	
	//has to be cointegrated + have a half-life inside of band
	screen.passed = screen.johansen.isCointegrated && screen.residualOU.meanReverting && screen.residualOU.halfLife >= minHalfLife && screen.residualOU.halfLife <= maxHalfLife;
	return screen;
}

