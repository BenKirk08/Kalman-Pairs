#include "Market.h"
#include "Holdout.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <sys/stat.h>
#include <thread>

/**
 * Dates
 */

//turns a date into a number-> quicker to compare than text
int dateToInt(const std::string& date) {
	if (date.empty()) {
		return 0;
	}
	
	if (date.size() != 10 || date[4] != '-' || date[7] != '-') { //"2023-01-04" -> 20230104
		throw std::runtime_error("bad date (want YYYY-MM-DD): " + date);
	}
	
	int value = 0;
	for (size_t count = 0; count < 10; count++)
	{
		if (count != 4 && count != 7) { //not a dash
			if (date[count] < '0' || date[count] > '9') { 
				throw std::runtime_error("bad date (want YYYY-MM-DD): " + date);
			}
			value = value * 10 + (date[count] - '0');
			
		}

	}
	return value;
	
}

//the other way round -> number back into text
std::string dateToString(int date) 
{
	
	if (date == 0) 
	{
		return "";
	}
	char buffer[16];
	std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d", date / 10000, (date / 100) % 100, date % 100); //20230104-> "2023-01-04"
	
	return buffer;
}


//gets the short name from a file path
static std::string tickerName(const std::string& path)
{
	size_t slash = path.find_last_of('/');
	std::string name = "";

	if (slash == std::string::npos) { //no folders
		
		name = path;
	}
	else {
		name = path.substr(slash + 1);
	}
	
	size_t cut = name.find("_Data");

	if (cut != std::string::npos) { //"v_Data.csv" -> "v"
		name = name.substr(0, cut);
	}
	return name;
}

//this only works on some types of computer
#if defined(__GNUC__) && defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
/**
 * Reading a file
 */

//reads up to 8 digits at once-> count is how many there were
static unsigned long long digitRun(const char* text, int& count) {
	unsigned long long word;
	
	//1st char is lowest byte
	std::memcpy(&word, text, sizeof(word));
	
	//digits become 0-9 + anything else goes above 9
	word ^= 0x3030303030303030ULL;

	//marks each of the bytes that isn't a digit
	unsigned long long notDigit = ((word + 0x0606060606060606ULL) | word) & 0xF0F0F0F0F0F0F0F0ULL;
	if (notDigit) {  //1st marked byte = 1st char thats not a digit
		count = (int)(__builtin_ctzll(notDigit) >> 3);
		
	}
	else {
		count = 8;
	}
	
	if (count == 0)
	{
		return 0;
	}
	
	word <<= 8 * (8 - count); //move digits to top -> rest counts as 0s 
	
	// pairs of digits
	word = ((word * 2561) >> 8) & 0x00FF00FF00FF00FFULL;
	word = ((word * 6553601) >> 16) & 0x0000FFFF0000FFFFULL; //4 digits each
	return (word * 42949672960001ULL) >> 32; //All 8
}
#endif
//reads a price-> strtod gets slower w/more threads so only used if needed
static double parseNumber(const char* start, const char** after) 
{
	// 10^22's the biggest power of 10 thats exact
	static const double POW10[23] = {1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11,
			1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};
	
	//not a number e.g empty -> strtod would carry on into next row
	if (!((*start >= '0' && *start <= '9') || *start == '.' || *start == '-' || *start == '+')) {
		//nothing was read
		*after = start;
		return 0.0;
	}
#if defined(__GNUC__) && defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
	//normal price ->less than 8 digits each side of the point 
	static const unsigned long long WHOLE_POW10[8] = {1, 10, 100, 1000, 10000, 100000, 1000000, 10000000};
	int wholeCount = 0;
	int fractionCount = 0;
	unsigned long long whole = digitRun(start, wholeCount);

	if (wholeCount < 8) {
		const char* numberEnd = start + wholeCount;
		unsigned long long fraction = 0;
		if (*numberEnd == '.') 
		{
			fraction = digitRun(numberEnd + 1,fractionCount);
			numberEnd += 1 + fractionCount;
			
		}

		if (fractionCount < 8 && wholeCount + fractionCount > 0 && *numberEnd != 'e' && *numberEnd != 'E') { //at most 14 digits -> the answer's always exact
			unsigned long long fastMantissa = whole * WHOLE_POW10[fractionCount] + fraction;
			*after = numberEnd;
			return ((double)fastMantissa / POW10[fractionCount]);
		}
	}
#endif
	const char* cursor = start;
	unsigned long long mantissa = 0;
	int digits = 0;
	int fractionDigits = 0;
	bool seenDot = false;
	bool anyDigit = false;
	bool reading = true;
	
	while (reading) {
		char ch = *cursor;

		if (ch >= '0' && ch <= '9') {
			anyDigit = true;

			if (mantissa != 0 || ch != '0') { //0s at start don't count
				
				digits += 1;
			} 
			if (digits <= 18) {
				mantissa = mantissa * 10 + (unsigned long long)(ch - '0'); //18 digits always fits
			}
			if (seenDot) // how much to divide by after
			{
				fractionDigits += 1;
			}
			cursor += 1;
			
		}
		else if (ch == '.' && !seenDot) { //1st . in a number
			seenDot = true;
			cursor += 1;
		}
		else { //end of a number
			reading = false;
		}
	}
	
	if (anyDigit && digits <= 18 && mantissa < (1ULL << 53) && fractionDigits <= 22 && *cursor != 'e' && *cursor != 'E') { //answer's only exact if both of these are
		*after = cursor;
		return ((double)mantissa / POW10[fractionDigits]);
	}
	char* end = nullptr;
	double value = std::strtod(start, &end); //anything odd e.g minus-> let library do it
	*after = end;
	
	return value;
}


//reads a whole file in a single go
static std::unique_ptr<char[]> readWholeFile(std::FILE* handle, size_t& length) {
	size_t capacity = 1 << 16; //Only used if size isnt known
	struct stat info;
	
	
	if (fstat(fileno(handle), &info) == 0 && S_ISREG(info.st_mode) && info.st_size > 0) { //size can only be trusted if its a normal file
		capacity = (size_t)info.st_size + 1;
	}
	
	//8 extra as parseNumber looks at 8 at a time
	std::unique_ptr<char[]> text(new char[capacity + 8]);
	length = 0;
	size_t got = 1;
	
	
	
	//Reads 64KB each time until there's nothing left
	while (got > 0)
	{
		got = std::fread(text.get() + length, 1, std::min(capacity - length, (size_t)1 << 16), handle);
		length += got;
		if (length >= capacity) {  //Bigger than it said-> double space
			capacity *= 2;
			std::unique_ptr<char[]> bigger(new char[capacity + 8]);
			std::memcpy(bigger.get(), text.get(), length);
			text = std::move(bigger);
		}
	}
	
	std::memset(text.get() + length, 0, 8);
	return text;
}
	
//loads a price file into a list of days
Series loadSeries(const std::string& file, int dataEnd) {
	Series series;
	
	series.file = file;
	series.name = tickerName(file);
	std::FILE* handle = std::fopen(file.c_str(), "rb");
	if (!handle) {
		throw std::runtime_error("couldnt open data file: " + file + " -> check the file exists and you are running from the project folder");
	}
	size_t textSize = 0;
	std::unique_ptr<char[]> text = readWholeFile(handle, textSize);
	
	std::fclose(handle);
	
	const char* cursor = text.get(); //Ends in 0 -> can't read past it
	const char* textEnd = cursor + textSize;
	while (cursor < textEnd && *cursor != '\n') { //skip header
		cursor += 1;
	}
	
	if (cursor < textEnd) {
		cursor += 1;
	}
	
	//uses whichever of the 2 dates is earlier
	int sealDate = holdoutCutoff(file);
	if (sealDate != 0 && (dataEnd == 0 || sealDate < dataEnd)) 
	{
		dataEnd = sealDate;
		
	}
	
	//A rough guess of how many rows there are
	series.date.reserve(textSize / 48);
	series.open.reserve(textSize / 48);
	series.close.reserve(textSize / 48);
	double NaN = std::nan("");
	bool anyRow = false; //if a file has any prices at all

	
	// Goes through file a row at a time
	while (cursor < textEnd) {
		const char* lineEnd = static_cast<const char*>(std::memchr(cursor, '\n', (size_t)(textEnd - cursor)));
		
		if (!lineEnd) {  //last line w/no newline
			lineEnd = textEnd;
		}
		if (lineEnd - cursor >= 10 && cursor[4] == '-' && cursor[7] == '-') { //starts w/a date -> its a price row 
			int date = 0;
			bool ok = true;
			
			for (int count = 0; count < 10 && ok; count++) { //each digit of date
				if (count != 4 && count != 7) { //not a dash
					if (cursor[count] < '0' || cursor[count] > '9') {
						ok = false;
					}
					else {
						date = date * 10 + (cursor[count] - '0');
					}
					
				} 
			}

			//the 4 prices -> open, high, low, close
			double ohlc[4];
			const char* field = cursor + 10; //just after date

			for (int column = 0; column < 4 && ok; column++) {  //each of the 4 prices
				if (field >= lineEnd || *field != ',') {
					ok = false;
				}
				else {
					field += 1;
					const char* after = nullptr;

					ohlc[column] = parseNumber(field, &after);

					if (after == field) { //not a number
						ok = false;
						
					}
					field = after;
				}
				
			}
			if (!ok || field > lineEnd) {
				throw std::runtime_error("bad row in data file: " + file);
			}

			//a price has to be above 0 as its not possible to log it otherwise
			if (!(ohlc[3] > 0.0) || !std::isfinite(ohlc[3])) 
			{
				throw std::runtime_error("close is not a positive number in data file: " + file);
			}
			anyRow = true;
			
			if (dataEnd == 0 || date <= dataEnd) { //end date itself is kept 
				double open = ohlc[0];
				double high = ohlc[1];
				double low = ohlc[2];
				double close = ohlc[3];
				
				//open has to be between low + high or its not used
				bool openOK = open > 0.0 && open >= low * (1.0 - 1e-6) && open <= high * (1.0 + 1e-6);
				
				if (openOK) {
					series.open.push_back(open);
				}
				else {
					series.badOpens += 1;
					series.open.push_back(NaN);
				}
				
				series.date.push_back(date);
				series.close.push_back(close);

			}
		}
		else if (lineEnd - cursor > 1) { //not a price + not blank
			throw std::runtime_error("bad row in data file: " + file);
		}
		
		cursor = lineEnd + 1;
	}
	
	//empty file -> error (all cut off by date is fine though)
	if (!anyRow) {
		throw std::runtime_error("no price rows in data file: " + file);
	}
	
	series.lnClose.resize(series.close.size());
	for (size_t index = 0; index < series.close.size(); index++)
	{
		series.lnClose[index] = std::log(series.close[index]);
	}
	
	return series;
	
}
	

/**
 * Lining up 2 shares
 */



//copies a block of values on to the end of a list
template <typename Value> static void appendRun(std::vector<Value>& target, const std::vector<Value>& source, size_t first, size_t count) 
{
	target.insert(target.end(), source.data() + first, source.data() + first + count);
}


//matches 2 shares up by date -> only keeps the days in both
void alignPair(const Series& seriesA, const Series& seriesB, PairData& out) 
{
	out.nameA = seriesA.name;
	out.nameB = seriesB.name;
	

	//clears anything that the last pair left behind
	out.ownDate.clear();
	out.ownOpenA.clear();
	out.ownOpenB.clear();
	out.ownCloseA.clear();
	out.ownCloseB.clear();
	out.ownLnA.clear();
	out.ownLnB.clear();

	
	if (!seriesA.date.empty() && !seriesB.date.empty()) { //same days in both -> just point at them (no copying)
		int start = std::max(seriesA.date.front(), seriesB.date.front());
		
		//finds the 1st day that they both have
		size_t firstA = (size_t)(std::lower_bound(seriesA.date.begin(), seriesA.date.end(), start) - seriesA.date.begin());
		size_t firstB = (size_t)(std::lower_bound(seriesB.date.begin(), seriesB.date.end(), start) - seriesB.date.begin());
		size_t countA = seriesA.date.size() - firstA;
		size_t countB = seriesB.date.size() - firstB;

		if (countA == countB && countA > 0 && std::memcmp(&seriesA.date[firstA], &seriesB.date[firstB], countA * sizeof(int)) == 0) { //only works if every date matches
			out.n = countA;
			
			out.date = &seriesA.date[firstA];
			out.openA = &seriesA.open[firstA];
			out.closeA = &seriesA.close[firstA];
			out.lnA = &seriesA.lnClose[firstA];
			out.openB = &seriesB.open[firstB];
			out.closeB = &seriesB.close[firstB];
			out.lnB = &seriesB.lnClose[firstB];
			return;
		}
	}

	//Days are different-> only keep ones in both
	size_t maxCommon = std::min(seriesA.date.size(), seriesB.date.size()); // can't be longer than the shorter 1
	out.ownDate.reserve(maxCommon);
	out.ownOpenA.reserve(maxCommon);
	out.ownOpenB.reserve(maxCommon);
	out.ownCloseA.reserve(maxCommon);
	out.ownCloseB.reserve(maxCommon);

	out.ownLnA.reserve(maxCommon);
	out.ownLnB.reserve(maxCommon);
	size_t sizeA = seriesA.date.size();
	size_t sizeB = seriesB.date.size();
	size_t indexA = 0;
	size_t indexB = 0;
	while (indexA < sizeA && indexB < sizeB) {
		if (seriesA.date[indexA] == seriesB.date[indexB]) 
		{
			
			//count days in a row that match + copy them together
			size_t longest = std::min(sizeA - indexA, sizeB - indexB);
			size_t matching = 1;
			while (matching < longest && seriesA.date[indexA + matching] == seriesB.date[indexB + matching]) {
				matching += 1;
			}
			
			appendRun(out.ownDate, seriesA.date, indexA, matching);
			appendRun(out.ownOpenA, seriesA.open, indexA, matching);
			appendRun(out.ownCloseA, seriesA.close, indexA, matching);
			appendRun(out.ownLnA, seriesA.lnClose, indexA, matching);
			appendRun(out.ownOpenB, seriesB.open, indexB, matching);
			appendRun(out.ownCloseB, seriesB.close, indexB, matching);
			appendRun(out.ownLnB, seriesB.lnClose, indexB, matching);
			indexA += matching;
			indexB += matching;
		} else if (seriesA.date[indexA] < seriesB.date[indexB]) { //only A has this day
			indexA += 1;
		}
		else { //Only B has it
			indexB += 1;
		}
	}
	
	//set last as vectors can move while they grow
	out.n = out.ownDate.size();
	out.date = out.ownDate.data();
	out.openA = out.ownOpenA.data();
	out.closeA = out.ownCloseA.data();
	out.lnA = out.ownLnA.data();
	out.openB = out.ownOpenB.data();
	out.closeB = out.ownCloseB.data();
	out.lnB = out.ownLnB.data();
}

//reads a list of pairs-> label,fileA,fileB,group
std::vector<PairSpec> readPairList(const std::string& listFile) {
	std::FILE* handle = std::fopen(listFile.c_str(), "rb");
	
	if (!handle) {
		throw std::runtime_error("couldnt open pair list: " + listFile);
	}
	
	std::string text;
	char chunk[1 << 16];
	size_t bytesRead = std::fread(chunk, 1, sizeof(chunk), handle);

	while (bytesRead > 0) {
		text.append(chunk, bytesRead);
		bytesRead = std::fread(chunk, 1, sizeof(chunk), handle);
	}

	std::fclose(handle);
	
	std::vector<PairSpec> specs;
	size_t position = text.find('\n'); //skip header
	if (position == std::string::npos) { // only a header
		position = text.size();
	}
	else
	{
		position += 1;
	}
	
	while (position < text.size()) {
		size_t lineEnd = text.find('\n', position);

		if (lineEnd == std::string::npos) {
			lineEnd = text.size();
		}
		
		std::string line = text.substr(position, lineEnd - position);
		position = lineEnd + 1;
		if (!line.empty() && line.back() == '\r') //windows line ending
		{
			line.pop_back();
		}
		
		if (!line.empty()) {
			PairSpec spec;
			std::string* fields[4] = {&spec.label, &spec.fileA, &spec.fileB, &spec.group}; //same order as file
			size_t fieldStart = 0;
			
			for (int count = 0; count < 4 && fieldStart <= line.size(); count++) {//stops early if there isnt a group as its optional
				size_t comma = line.find(',', fieldStart);
				if (comma == std::string::npos) {
					comma = line.size();
				}
				*fields[count] = line.substr(fieldStart, comma - fieldStart);
				fieldStart = comma + 1;
			}

			if (spec.fileA.empty() || spec.fileB.empty()) {
				throw std::runtime_error("bad row in pair list: " + line);

			}
			
			specs.push_back(spec);
		}
	}
	return specs;
}


	
/**
 * Threads
 */
//How many threads this computer can run at once
unsigned hardwareThreads() {
	unsigned cores = std::thread::hardware_concurrency();
	if (cores) {
		return cores;
	}
	return 1; //system doesnt know
}

//what each thread does -> keeps taking next job until there's none left
static void runJobs(size_t count, const std::function<void(size_t)>& work, std::atomic<size_t>& nextIndex, std::exception_ptr& firstError, std::mutex& errorLock) {
	size_t job = nextIndex.fetch_add(1, std::memory_order_relaxed);
	
	while (job < count) 
	{
		try {
			work(job);
			job = nextIndex.fetch_add(1, std::memory_order_relaxed);
		}
		catch (...) 
		{
			std::lock_guard<std::mutex> guard(errorLock);
			
			if (!firstError) { //Only keep the 1st error
				firstError = std::current_exception();
			}
			//no more jobs get given out
			nextIndex.store(count, std::memory_order_relaxed);
			job = count;
		}
		
	}
	
}

//shares a list of jobs out between the threads
void parallelFor(size_t count, unsigned threads, const std::function<void(size_t)>& work) 
{
	if (threads == 0) 
	{
		threads = hardwareThreads();
	}
	
	if (threads > count) { //cant have more threads than jobs
		threads = (unsigned)count;
	}
	
	if (threads <= 1) {
		for (size_t index = 0; index < count; index++) {  //just do them in order
			work(index);
		}
		
		return;
	}
	
	std::atomic<size_t> nextIndex{0};
	std::exception_ptr firstError;
	std::mutex errorLock;
	std::vector<std::thread> pool;
	pool.reserve(threads);

	for (unsigned index = 0; index < threads; index++) {  //starts every thread
		pool.push_back(std::thread(runJobs, count, std::cref(work), std::ref(nextIndex), std::ref(firstError), std::ref(errorLock)));
	}
	
	for (std::thread& thisThread : pool) { //waits for every thread
		thisThread.join();
	}

	if (firstError)
	{
		std::rethrow_exception(firstError);
	}
	
}

/**
 * Market
 */

// loads every file pairs need-> each only once
void Market::load(const std::vector<PairSpec>& specs, int dataEnd, unsigned threads) {
	std::vector<std::string> files;
	
	for (const PairSpec& spec : specs) { // both files of every pair
		for (const std::string& thisFile : {spec.fileA, spec.fileB}) 
		{
			if (indexByFile.count(thisFile) == 0) { //1st time this file's been seen
				indexByFile[thisFile] = files.size() + allSeries.size();
				files.push_back(thisFile);
			}
			
		}
	}
	size_t firstNew = allSeries.size();
	allSeries.resize(firstNew + files.size());
	
	
	//Each file has its own slot-> threads can't clash
	parallelFor(files.size(), threads, [&](size_t k) { 
		allSeries[firstNew +k] = std::make_unique<Series>(loadSeries(files[k], dataEnd));
	});
	
}


//gets a share thats already been loaded
const Series& Market::series(const std::string& file) const {
	if (indexByFile.count(file) == 0) {
		throw std::runtime_error("ticker file was never loaded: " + file);
	}
	
	return *allSeries[indexByFile.at(file)];
}

//drops rows b4 a date + returns how many
size_t Market::dropBefore(const std::string& file, int firstDate) {
	if (indexByFile.count(file) == 0) { // never loaded
		return 0;
	}
	Series& ticker = *allSeries[indexByFile.at(file)];
	size_t cut = (size_t)(std::lower_bound(ticker.date.begin(), ticker.date.end(), firstDate) - ticker.date.begin()); //Finds the 1st row thats kept
	ticker.date.erase(ticker.date.begin(), ticker.date.begin() + (std::ptrdiff_t)cut);
	ticker.open.erase(ticker.open.begin(), ticker.open.begin() + (std::ptrdiff_t)cut);
	ticker.close.erase(ticker.close.begin(), ticker.close.begin() + (std::ptrdiff_t)cut);
	ticker.lnClose.erase(ticker.lnClose.begin(), ticker.lnClose.begin() + (std::ptrdiff_t)cut);

	return cut;
}

//Adds up days in every file
size_t Market::rows() const {
	size_t total = 0;
	
	for (const std::unique_ptr<Series>& ticker : allSeries) 
	{
		total += ticker->date.size();
		
	}
	
	return total;
}


