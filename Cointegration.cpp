//Johansen test-> checks if 2 shares stay linked over time
#include "Cointegration.h"
#include "Matrix.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <iomanip>
#include <iostream>

//Gets the daily changes + levels w/a average taken off each
Residuals buildResiduals(const std::vector<AlignedBar>& bars) {
	size_t barCount = bars.size();
	Residuals residuals;
	
	//starts at 1 as 1st day has no change
	std::vector<Vec2> changes;  //log price today - yesterday
	
	//yesterday's log price
	std::vector<Vec2> levels;
	
	for (size_t day = 1; day < barCount; day++) {   //every day after the 1st
		double changeA = bars[day].lnCloseA - bars[day - 1].lnCloseA;
		double changeB = bars[day].lnCloseB - bars[day - 1].lnCloseB;
		changes.push_back({changeA, changeB});
		levels.push_back({bars[day - 1].lnCloseA, bars[day - 1].lnCloseB}); //yesterday NOT today
	}
	
	size_t usableRows = changes.size(); //1 less as 1st day has no change
	
	// works out an average of each column
	double meanDyA = 0;
	double meanDyB = 0;
	double meanYA = 0;
	double meanYB = 0;
	
	for (size_t index = 0; index < usableRows; index++) {
		meanDyA += changes[index][0];
		meanDyB += changes[index][1];
		meanYA += levels[index][0];

		meanYB += levels[index][1];
	}
	
	meanDyA /= (double)usableRows;
	meanDyB /= (double)usableRows;
	meanYA /= (double)usableRows;
	meanYB /= (double)usableRows;
	residuals.meanDy = {meanDyA, meanDyB};
	
	for (size_t index = 0; index < usableRows; index++)   //taking off mean is all thats needed here
	{
		residuals.R0.push_back({changes[index][0] - meanDyA, changes[index][1] - meanDyB});
		residuals.R1.push_back({levels[index][0] - meanYA, levels[index][1] - meanYB});
	}
	
	return residuals;
}
	

//Builds the 4 matrices that this test needs from the rows
MomentMatrices computeMoments(const Residuals& residuals) {
	size_t rowCount = residuals.R0.size();
	MomentMatrices S{}; //Starts at 0
	

	for (size_t index = 0; index < rowCount; index++) { //adds up products of every row
		for (size_t row = 0; row < 2; row++) { //every part of the 2x2 matrix 
			for (size_t column = 0; column < 2; column++) 
			{
				S.S00[row][column] += residuals.R0[index][row] * residuals.R0[index][column];
				S.S11[row][column] += residuals.R1[index][row] * residuals.R1[index][column];
				S.S01[row][column] += residuals.R0[index][row] * residuals.R1[index][column];
			}
			
		}
	}

	for (size_t row = 0; row < 2; row++) { //Turns each of  the sums into an average
		for (size_t column = 0; column < 2; column++)
		{ 
			S.S00[row][column] /= (double)rowCount;
			S.S11[row][column] /= (double)rowCount;
			S.S01[row][column] /= (double)rowCount;
		}
		
	}

	//flipped so don't need to work out again
	S.S10 = transpose(S.S01);
	
	return S;
}

//finds eigenvalues -> how strongly levels are linked to changes
Vec2 johansenEigenvalues(const MomentMatrices& S) {
	Mat2 K = multiply(multiply(multiply(inverse(S.S11), S.S10), inverse(S.S00)), S.S01); //Gives an error if a matrix can't be inverted
	return eigenvalues(K);
}

//how far trace0 must be to pass (5% level)-> worked out by simulating unrelated pairs as textbook value let too many through
const std::array<double, 12> KAPPA_GRID = {0, 0.5, 1, 1.5, 2, 2.5, 3, 4, 5, 6, 8, 10}; // size of drift
const std::array<double, 12> CV_TRACE0 = {18.36, 17.96, 17.68, 17.15, 16.90, 16.62, 16.20, 15.80, 15.68, 15.61, 15.61, 15.4943}; //trace0 needed for each drift


//Critical value ->a straight line between the 2 nearest values in table
static double traceCriticalValue(double kappa)
{
	if (kappa >= KAPPA_GRID.back()) { 
		return CV_TRACE0.back();
	}
	
	//starts at 1 -> there's always a value to its left
	size_t index = 1;
	
	while (KAPPA_GRID[index] < kappa) { //find 1st value that isn't below kappa
		index += 1;
	}
	double weight = (kappa - KAPPA_GRID[index - 1]) / (KAPPA_GRID[index] - KAPPA_GRID[index - 1]); //0 = left value, 1 = right value
	
	return CV_TRACE0[index - 1] + weight * (CV_TRACE0[index] - CV_TRACE0[index - 1]);
}
	
//smallest critical value thats in the table
double johansenSmallestCritical() {
	return *std::min_element(CV_TRACE0.begin(), CV_TRACE0.end());
}

//largest critical value thats in the table 
double johansenLargestCritical() {
	return (*std::max_element(CV_TRACE0.begin(), CV_TRACE0.end()));
	
}

//Runs the full test on a set of days
JohansenResult johansenTest(const std::vector<AlignedBar>& bars) {
	Residuals residuals = buildResiduals(bars);
	MomentMatrices S = computeMoments(residuals);
	double rowCount = (double)residuals.R0.size(); //no. of rows used
	return johansenFromMoments(S, residuals.meanDy, rowCount);
}

//Works out answer of the test from the 4 matrices
JohansenResult johansenFromMoments(const MomentMatrices& S, const Vec2& meanDy, double rowCount) {
	Vec2 eigenvalues = johansenEigenvalues(S);  //[0] is larger 1
	
	JohansenResult result;
	
	//A bigger eigenvalue -> a bigger trace -> a stronger link
	result.trace0 = -rowCount * (std::log(1.0 - eigenvalues[0]) + std::log(1.0 - eigenvalues[1]));
	result.trace1 = -rowCount * std::log(1.0 - eigenvalues[1]);
	
	// Size of average drift compared to the noise
	Mat2 inverseS00 = inverse(S.S00);
	double kappaSq = rowCount * (meanDy[0] * (inverseS00[0][0] * meanDy[0] + inverseS00[0][1] * meanDy[1]) + meanDy[1] * (inverseS00[1][0] * meanDy[0] + inverseS00[1][1] * meanDy[1]));
	
	// comes out 2 too big on average -> take it off
	result.drift = std::sqrt(std::max(kappaSq - 2.0, 0.0)); //can't square root a negative
	result.criticalValue = traceCriticalValue(result.drift);

	
	//trace0's the only thing that decides answer
	result.isCointegrated = result.trace0 > result.criticalValue;
	
	return result;
}


//Same answer as johansenTest but w/o storing any of the rows
JohansenResult johansenExact(const double* lnA, const double* lnB, size_t barCount) {
	size_t usableRows = barCount - 1; //1st day has no change
	double meanDyA = 0;
	double meanDyB = 0;
	double meanYA = 0;
	double meanYB = 0;
	for (size_t day = 1; day < barCount; day++) {
		double changeA = lnA[day] - lnA[day - 1];
		double changeB = lnB[day] - lnB[day - 1];
		meanDyA += changeA;
		meanDyB += changeB;
		meanYA += lnA[day - 1];
		meanYB += lnB[day - 1]; // yesterday NOT today
		
	}
	meanDyA /= (double)usableRows;
	meanDyB /= (double)usableRows;
	meanYA /= (double)usableRows;
	meanYB /= (double)usableRows;

	MomentMatrices S{};
	for (size_t day = 1; day < barCount; day++) {
		double changeA = lnA[day] - lnA[day - 1];
		double changeB = lnB[day] - lnB[day - 1];
		Vec2 R0 = {changeA - meanDyA, changeB - meanDyB}; //same rows as buildResiduals but only used once
		Vec2 R1 = {lnA[day - 1] - meanYA, lnB[day - 1] - meanYB};
		
		for (size_t row = 0; row < 2; row++) {
			for (size_t column = 0; column < 2; column++) 
			{
				S.S00[row][column] += R0[row] * R0[column];
				S.S11[row][column] += R1[row] * R1[column];
				S.S01[row][column] += R0[row] * R1[column];
			}
		}
	}
	
	for (size_t row = 0; row < 2; row++) { //every part of the 2x2 matrix
		for (size_t column = 0; column < 2; column++)
		{
			S.S00[row][column] /= (double)usableRows; //sums-> averages
			S.S11[row][column] /= (double)usableRows;
			S.S01[row][column] /= (double)usableRows;
		}
	}
	
	S.S10 = transpose(S.S01);
	return johansenFromMoments(S, {meanDyA, meanDyB}, (double)usableRows);
}


//prints the result of this test
void outputJohansenResults(const JohansenResult& result) 
{
	std::cout << "\n<------Cointegration (Johansen)------>\n" << std::fixed << std::setprecision(2);
	if (result.isCointegrated) 
	{
		std::cout << "IS cointegrated at 5%";
	}
	else {
		std::cout << "is NOT cointegrated at 5%";
	}
	
	std::cout << " -> trace " << result.trace0 << " vs threshold " << result.criticalValue;
	std::cout << " (needs to be above. threshold set by drift " << result.drift << ")\n";
	
	std::cout << std::defaultfloat << std::setprecision(6); //put number format back to normal
	

}


