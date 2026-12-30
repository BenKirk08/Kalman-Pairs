//Kalman filter -> tracks alpha + beta in lnA = alpha + beta * lnB
#pragma once

#include <cstddef>
#include <vector>
#include "DataLoader.h"
#include "Matrix.h"

//all of the settings for the filter
struct KalmanParams 
{
	double Q = 1e-6; // how much alpha + beta can drift per day
	
	//starting noise ->data takes over later if adaptive
	double R = 1e-4;
	bool adaptiveR = false; //False -> R never changes
	
	//share of old average kept each day-> about 50 days of memory
	double lambda = 0.98;
	double minR = 1e-8; // R can't go below this as a variance must be positive 
	
	//days b4 R starts adapting -> gives P time to settle
	size_t warmUp = 60;
};


//What filter knows at this point in time
struct KalmanFilter {
	Vec2 x; //[alpha, beta]
	Mat2 P; //How unsure we are about alpha + beta
	double Q; //drift per day
	double R; //how noisy a day's price is
	bool adaptiveR;
	double lambda;
	double minR;
	size_t warmUp;
	size_t stepsSeen; // Days seen so far (only if adaptive)
	double avgSqSurprise; //running average of surprise^2
};

KalmanFilter initialiseKalman(const AlignedBar& firstBar, const KalmanParams& params);


//creates a filter from 2 log prices instead
KalmanFilter initialiseKalman(double lnCloseA, double lnCloseB, const KalmanParams& params);
	
//result of a single day
struct KalmanStepResult 
{
	double innovation; //the surprise-> this is the spread we trade
	double S; //how big filter expected surprise to be
	double betaPrior; // beta b4 today's update
};

// results of every day
struct KalmanOutput 
{
	//index matches bar index+1 as filter starts on 2nd day
	std::vector<std::string> dates;
	std::vector<double> beta;//beta each  day
	std::vector<double> betaPrior; //Beta the surprise was measured w/
	std::vector<double> alphaPrior; //alpha surprise was measured w/
	std::vector<double> spread; //the surprise each day
	std::vector<double> S; //expected size of surprise
	std::vector<double> R; //R used that day
	size_t daysAtFloor = 0; //days R was stuck at its minimum
};

// predicts then updates filter for a day
KalmanStepResult kalmanStep(KalmanFilter& filter,const AlignedBar& bar);
	
//does actual step -> 1 above just calls this
KalmanStepResult kalmanStep(KalmanFilter& filter, double lnCloseA, double lnCloseB);

//average of surprise^2 / S ->about 1 if filter's set right
double computeNIS(const KalmanOutput& kalman, size_t start, size_t end);
double nisBand(size_t n); //how far from 1 it can be by chance
void outputNISResults(const KalmanOutput& kalman, size_t start, size_t end);


// higher -> better fit (picks Q + R w/o looking at profit)
double kalmanLogLikelihood(const KalmanOutput& kalman, size_t start, size_t end);

KalmanOutput runKalman(const std::vector<AlignedBar>& bars, const KalmanParams& params);
void outputKalmanResults(const KalmanOutput& kalman);



