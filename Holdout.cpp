#include "Holdout.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

//true once hidden data's been opened for this run
static bool unsealed = false;
	
// checks if the hidden data's allowed to be read
bool holdoutUnsealed() {
	return unsealed;
}

//Finds where a file really is-> links followed + all lower case 
static std::string realLocation(const std::filesystem::path& path) {
	std::error_code problem;
	std::filesystem::path fullPath = std::filesystem::weakly_canonical(path, problem);
	
	if (problem) 
	{
		fullPath = std::filesystem::absolute(path, problem);
	}
	std::string location = (fullPath.lexically_normal()).string();

	for (char& thisLetter : location) { //makes each letter lower case
		thisLetter = (char)std::tolower((unsigned char)thisLetter);
	}
	
	//takes any / off the end
	while (location.size() > 1 && location.back() == '/') {
		location.pop_back();
	}
	
	return location;
}


//Gets the last date thats allowed for a file
int holdoutCutoff(const std::string& file) {
	if (unsealed) {
		return 0;
	}
	
	//only files in these folders are allowed past cutoff
	static const std::string handFiles = realLocation("Data/Input");
	static const std::string synthetic = realLocation("Data/Input/synthetic");
	static const std::string simulated = realLocation("Data/Output/montecarlo/paths_tmp");
	
	std::filesystem::path path(file);
	std::filesystem::path parent = path.parent_path();
	
	if (parent.empty()) { //no folder given -> current 1
		parent = ".";
	}
	std::string folder = realLocation(parent);
	
	if (folder == handFiles || folder == synthetic) {
		return 0;

	}
	if (folder == simulated || folder.compare(0, simulated.size() + 1, simulated + "/") == 0) {
		return 0;
	}
	return HOLDOUT_LAST_DEV_DATE;

}

//runs a command + returns whatever it printed
static std::string capture(const std::string& command, bool& worked) {
	std::string printed;
	worked = false;
	std::FILE* pipe = popen(command.c_str(), "r");
	if (!pipe)
	{
		return printed;
	}

	char buffer[512];
	
	while (std::fgets(buffer, sizeof(buffer), pipe)) { 
		printed += buffer;
	}
	worked = pclose(pipe) == 0;
	
	//takes new lines off the end
	while (!printed.empty() && (printed.back() == '\n' || printed.back() == '\r')) {
		
		printed.pop_back();
	}
	return printed;
}

//puts quotes round text-> its safe in a command
static std::string quoted(const std::string& text) {
	std::string result = "'";
	
	for (char letter : text) { //copies each letter
		if (letter == '\'') {
			result += "'\\''";
			
		}
		else {
			result += letter;
		}
	}
	return result + "'";
}

//opens hidden data + writes it in the log
void unsealHoldout(const std::string& commandLine, const std::string& pairList) {
	bool worked = false;
	
	//a short code that identifies this list of pairs
	std::string fingerprint = "-";
	
	if (!pairList.empty()) 
	{
		std::string hash = capture("shasum -a 256 " + quoted(pairList) + " 2>/dev/null", worked);
		
		if (worked && hash.size() >= 16) {
			fingerprint = hash.substr(0, 16);
		}
	}

	std::time_t now = std::time(nullptr);
	char when[32];
	std::strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", std::localtime(&now));
	
	std::ofstream log("HOLDOUT_UNSEAL.log", std::ios::app);
	
	if (!log) {
		
		throw std::runtime_error("--unseal-holdout: couldnt write HOLDOUT_UNSEAL.log");
		
	}
	log << when << "  pairs " << fingerprint << "  " << commandLine << "\n";
	
	std::cerr << "\n*** HOLD-OUT UNSEALED: this run reads prices after " << HOLDOUT_LAST_DEV_DATE_TEXT;
	std::cerr << " (logged in HOLDOUT_UNSEAL.log) ***\n\n";
	unsealed = true;
}

