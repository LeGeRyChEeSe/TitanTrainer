#pragma once

#define VERSION_MAJOR 1
#define VERSION_MINOR 2
#define VERSION_PATCH 0

#define VERSION_TEXT_(a, b, c) #a "." #b "." #c
#define VERSION_TEXT(a, b, c) VERSION_TEXT_(a, b, c)
#define TITAN_TRAINER_VERSION VERSION_TEXT(VERSION_MAJOR, VERSION_MINOR, VERSION_PATCH)

// The version Str::News (LangStrings.inc) is about. Change both when a release has something to tell the players.
#define TITAN_TRAINER_NEWS "1.2.0"
