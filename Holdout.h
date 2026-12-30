#pragma once

#include <string>

// keeps data after 2022 hidden -> so can't tune settings on it by accident
const int HOLDOUT_LAST_DEV_DATE = 20221231;
const char* const HOLDOUT_LAST_DEV_DATE_TEXT = "2022-12-31";

//last date that can be read from a file (0 means no limit)
int holdoutCutoff(const std::string& file);
bool holdoutUnsealed();

//only called for --unseal-holdout -> logs who ran it + when
void unsealHoldout(const std::string& commandLine, const std::string& pairList);
