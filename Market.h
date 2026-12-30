#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

//loads price files + lines up 2 shares by date
//changes a date between text + a number (0-> no date)
int dateToInt(const std::string& date);
std::string dateToString(int date);


//all of the prices of a share w/the oldest 1st
struct Series {
	
	std::string file; //where it came from
	std::string name; //"Data/Input/v_Data.csv"  ->"v"
	std::vector<int> date; //20230104
	std::vector<double> open; //NaN if file's open can't be used
	std::vector<double> close;
	std::vector<double> lnClose; //log only worked out once 
	size_t badOpens = 0;  //how many opens couldn't be used
	
};

//reads a price file + drops anything after the end date -> so nothing else can see it
Series loadSeries(const std::string& file, int dataEnd = 0);
	
//2 shares on days they both have-> normally just points at them w/no copying
struct PairData {
	
	std::string nameA;
	std::string nameB;
	size_t n = 0; //days they both have
	const int* date = nullptr; //Index is the same day in all of these
	const double* openA = nullptr;
	const double* openB = nullptr;
	const double* closeA = nullptr;
	const double* closeB = nullptr;
	const double* lnA = nullptr;
	const double* lnB = nullptr;
	
	//only filled if the days of both shares didn't match
	std::vector<int> ownDate;
	std::vector<double> ownOpenA;
	std::vector<double> ownOpenB;
	std::vector<double> ownCloseA;
	std::vector<double> ownCloseB;
	std::vector<double> ownLnA;
	std::vector<double> ownLnB;
};

//the 2 shares must stay loaded while out's used
void alignPair(const Series& seriesA, const Series& seriesB, PairData& out);

//A row in the list of pairs
struct PairSpec {
	std::string label;
	std::string fileA;
	std::string fileB;
	
	std::string group;
};


std::vector<PairSpec> readPairList(const std::string& listFile);

//holds every share a list needs-> each file only read once
class Market {
public:
	//loads every file in the list (0 threads -> uses all of them)
	void load(const std::vector<PairSpec>& specs, int dataEnd, unsigned threads);
	const Series& series(const std::string& file) const;

	//drops rows b4 a date-> must be called b4 alignPair
	size_t dropBefore(const std::string& file, int firstDate);
	size_t tickers() const { //no. of different shares
		return allSeries.size();
	}
	
	
	size_t rows() const;  //Total no. of prices
	
private:
	std::vector<std::unique_ptr<Series>> allSeries;
	std::unordered_map<std::string, size_t> indexByFile; //File-> where it is in allSeries
	
};


// no. of threads that this computer has 
unsigned hardwareThreads();

//runs work(0) up to work(count - 1) across all of the threads
void parallelFor(size_t count, unsigned threads, const std::function<void(size_t)>& work);


