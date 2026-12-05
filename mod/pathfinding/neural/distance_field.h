// The network inputs and the neural driving use the distance fields of the neural pathing
// (distance_field.c). The fields have their own header because they are not part of the
// network API in neural.h.
#ifndef DISTANCE_FIELD_H
#define DISTANCE_FIELD_H

#include "sim.h"

// Distance field: for one squad, the travel cost to its destination from each grid cell
// within 60 m of its route, around blocking terrain. Cells close to walls cost extra. Costs
// count thirds of a cell side: a straight step costs 3 and a diagonal step 4.
typedef struct DistanceField DistanceField;

// Cost of a cell near the route with no way to the destination.
#define UNREACHED_THIRDS 0xffff
// `neural_get_field_meters()` result for a point off the field.
#define UNREACHED_FIELD_METERS 1e9f

// `neural_compute_squad_field` builds the field of `squad` from its route and destination, and
// keeps it until the next call for the same squad index or `neural_forget_distance_fields`. It
// returns false when the squad has no route, when its destination is outside the grid, blocked, or
// too far from the route to lie in the field, or when memory runs out.
bool neural_compute_squad_field(const Squad *squad);
// `neural_find_squad_field` returns the field of `squad`, or NULL when it has no valid one.
const DistanceField *neural_find_squad_field(const Squad *squad);
// `neural_forget_distance_fields` invalidates all fields and the cached terrain costs that they
// are built from. Call it when a new map or scenario starts.
void neural_forget_distance_fields(void);
// `neural_prepare_distance_fields` fills the cached terrain costs for vehicles and infantry. Call
// it before several threads compute fields at once; otherwise, they could fill the shared cache at
// the same time.
void neural_prepare_distance_fields(void);
// `neural_get_field_meters` returns the travel cost from `point` to the destination, in meters of
// straight travel through cells away from walls. A point on no reached cell links to the
// reached cell within 8 cells that has the lowest sum of its cost and the straight distance to
// it; without one, the result is `UNREACHED_FIELD_METERS`.
float neural_get_field_meters(const DistanceField *field, V2 point);
// `neural_follow_distance_field` walks from `point` toward the destination, each step to the
// neighbor cell with the lowest cost, and returns the first cell center at least `meters` away
// along the walk. It stops early at the destination, and returns `point` when it cannot link it to
// the field.
V2 neural_follow_distance_field(const DistanceField *field, V2 point, float meters);

#endif
