#pragma once

#define VERSION_MAJOR 1
#define VERSION_MINOR 3
#define VERSION_PATCH 0

#define VERSION_TEXT_(a, b, c) #a "." #b "." #c
#define VERSION_TEXT(a, b, c) VERSION_TEXT_(a, b, c)
#define TITAN_TRAINER_VERSION VERSION_TEXT(VERSION_MAJOR, VERSION_MINOR, VERSION_PATCH)
