#pragma once
	
#include <cstddef>
#include <vector>

#include "DataLoader.h"
#include "Matrix.h"

//both of the series w/their average taken off
struct Residuals { 
	
	std::vector<Vec2> R0; //Daily changes 
	std::vector<Vec2> R1;  //levels from day b4
	Vec2 meanDy; //average daily change -> decides which critical value's used 
};

//the 4 matrices that're used in this test
struct MomentMatrices {
	Mat2 S00;
	Mat2 S11;
	Mat2 S01;

	//00 = changes, 11 = levels, 01 = changes w/levels, 10 = 01 flipped
	Mat2 S10;
	
};
	
//everything that came out of a cointegration test
struct JohansenResult {
	double trace0; //tests for no link at all -> this decides answer

	//tests for at most 1 link (not used in answer)
	double trace1;
	double drift; //size of drift against noise -> 0 = none
	double criticalValue;  //trace0 has to beat this
	bool isCointegrated; //true -> pair moves together
};

	

Residuals buildResiduals(const std::vector<AlignedBar>& bars);
MomentMatrices computeMoments(const Residuals& residuals);
Vec2 johansenEigenvalues(const MomentMatrices& S);
JohansenResult johansenTest(const std::vector<AlignedBar>& bars);

//last part of the test-> used by full test + engine
JohansenResult johansenFromMoments(const MomentMatrices& S, const Vec2& meanDy, double T);

//same test but straight from 2 arrays of log prices
JohansenResult johansenExact(const double* lnA, const double* lnB, size_t barCount);

//range critical value can be in-> outside it answer's certain
double johansenSmallestCritical();
double johansenLargestCritical();
void outputJohansenResults(const JohansenResult& result);



