#pragma once

#include <string>
#include <vector>

//A day of prices for a share 
struct Bar {
	//yyyy-mm-dd-> so plain text compare puts them in order
	std::string date;
	double open;
	double high;
	double low;
	double close;
	long long volume; // shares traded that day
};


std::vector<Bar> loadCSV(const std::string& filename);

//a day that both of shares traded on
struct AlignedBar {
	std::string date;
	double closeA;
	double closeB; //closing price of each share on same day
	double lnCloseA;
	double lnCloseB; //natural log of closing prices
};


std::vector<AlignedBar> alignBars(const std::vector<Bar>& barsA, const std::vector<Bar>& barsB);
