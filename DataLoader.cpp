#include "DataLoader.h"
#include "Holdout.h"
	
#include <fstream>
#include <sstream>
#include <iostream>
#include <vector>
#include <cmath>
#include <stdexcept>

//reads a CSV file of daily prices into a list
std::vector<Bar> loadCSV(const std::string& filename) { 
	std::vector<Bar> bars;
	std::ifstream file(filename);

	if (!file.is_open()) { //no file -> stop here instead of crashing later
		throw std::runtime_error("couldnt open data file: " + filename + " -> check the file exists and you are running from the project folder");
	}
	
	std::string line;

	//rows after this date are never read-> empty means file isn't sealed
	std::string cutoff = "";
	if (holdoutCutoff(filename)) {
		cutoff = HOLDOUT_LAST_DEV_DATE_TEXT;
	}
	
	std::getline(file, line);  //skip heading row
	
	while (std::getline(file, line)) { //every row in a file
		if (!line.empty()) { //skips empty lines
			std::stringstream lineStream(line);
			std::string field;
			Bar bar;
			
			std::getline(lineStream, bar.date, ',');
			std::getline(lineStream, field, ',');
			bar.open = std::stod(field);
			std::getline(lineStream, field, ',');
			bar.high = std::stod(field);
			std::getline(lineStream, field, ',');
			bar.low = std::stod(field);
			std::getline(lineStream, field, ',');
			
			bar.close = std::stod(field);
			std::getline(lineStream, field, ',');
			bar.volume = std::stoll(field);
			
			if (cutoff.empty() || bar.date <= cutoff) { //only keep if it isnt hidden
				bars.push_back(bar);
			}
		}
	}
	if (bars.empty()) { //file opened but there wasn't a row in it
		throw std::runtime_error("no price rows in data file: " + filename);
	}
	
	return bars;
}

//lines up 2 shares by date -> only keeps days both traded
std::vector<AlignedBar> alignBars(const std::vector<Bar>& barsA, const std::vector<Bar>& barsB) {
	std::vector<AlignedBar> aligned;
	size_t indexA = 0; //where we're up to in A
	
	//Where we're up to in B
	size_t indexB = 0;
	
	//only keeps days that both have
	while (indexA < barsA.size() && indexB < barsB.size()) {
		if (barsA[indexA].date == barsB[indexB].date) { //same format -> text can be compared
			aligned.push_back({barsA[indexA].date, barsA[indexA].close, barsB[indexB].close, std::log(barsA[indexA].close), std::log(barsB[indexB].close)});
			indexA += 1;
			indexB += 1;
		}
		else if (barsA[indexA].date < barsB[indexB].date) { //A's date is earlier -> skip it 
			indexA += 1;
		} else { //B's date is earlier ->skip it
			indexB += 1;
			
		}
	}
	return aligned;
}
