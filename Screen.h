#pragma once

#include <cstddef>
#include <vector>
#include "Cointegration.h"
#include "Signals.h"

// Checks if a pair's worth trading ->only sees training days its given
//straight line fit -> y = alpha + beta * x
struct OlsFit {

	
	double alpha = 0;
	double beta = 1; //stays 1 if nothing to fit
	double residualSd = 0; //spread of points around line
};


OlsFit olsFit(const double* y, const double* x, size_t n);

//all of the results for a pair
struct PairScreen {
	JohansenResult johansen{}; //cointegration test 
	OlsFit ols; //Line of ln A against ln B
	OUResult residualOU{}; //how fast gap from the line closes
	bool passed = false;  //cointegrated + reverts at right speed
	
};

//scratch is a list thats reused for each pair
PairScreen screenPair(const double* lnA, const double* lnB, size_t n, double minHalfLife, double maxHalfLife, std::vector<double>& scratch);

