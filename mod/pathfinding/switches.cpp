// This file defines the on/off switches that the pathfinding code reads, and their defaults.
// docs/SWITCHES.md describes most of them. At each core load, the default value of a row in the
// settings table (mod/main/settings.cpp), where it has one, replaces the default set here.
#include "pathfinding.h"

using namespace std;

constinit bool switches::IsOrcaOn = true;
constinit bool switches::IsCrushOn = true;
constinit bool switches::IsSmoothRouteOn = true;
constinit bool switches::IsSmoothDrivingOn = true;
constinit bool switches::IsSetUpThreadsOn = true;
constinit bool switches::IsNeuralPathingOn = false;
constinit bool switches::IsFormationBoardingOn = false;
constinit bool switches::IsSquadCoordinationOn = true;
