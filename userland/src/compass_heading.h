#ifndef HAKIOS_COMPASS_HEADING_H
#define HAKIOS_COMPASS_HEADING_H

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

static inline bool compass_heading_usable(double magnetic, double accuracy, double age_seconds)
{
	return magnetic >= 0 && magnetic < 360 && isfinite(accuracy) && accuracy >= 0 &&
	    fabs(age_seconds) < 2;
}

#define COMPASS_CALIBRATION_SAMPLES 64
#define COMPASS_FIELD_TOLERANCE 15

struct compass_profile {
	double bias[3], field_strength, vertical;
};

struct compass_calibration {
	float samples[COMPASS_CALIBRATION_SAMPLES][3];
	float up[COMPASS_CALIBRATION_SAMPLES][3];
	unsigned count, next;
	struct compass_profile profile;
};

static inline double compass_field_strength(const float field[3])
{
	return hypot(hypot(field[0], field[1]), field[2]);
}

static inline bool compass_profile_valid(const struct compass_profile *profile)
{
	return profile->field_strength >= 20 && profile->field_strength <= 85 &&
	    fabs(profile->vertical) <= profile->field_strength + 0.01 &&
	    fabs(profile->bias[0]) <= 2000 && fabs(profile->bias[1]) <= 2000 &&
	    fabs(profile->bias[2]) <= 2000;
}

/* Matches kern.hakios.mag_calibration (bsd/sys/board/motion.h). */
struct compass_hub_calibration {
	uint32_t version, accuracy, fields;
	uint32_t bias[3], scale[3], matrix[9];
};

static inline float compass_calibration_value(uint32_t bits)
{
	float value;
	memcpy(&value, &bits, sizeof(value));
	return value;
}

static inline bool compass_hub_correct(const struct compass_hub_calibration *cal, float field[3])
{
	if (cal->version != 1 || cal->accuracy < 1 || cal->accuracy > 3 || !cal->fields || cal->fields > 7)
		return false;

	float adjusted[3], corrected[3];
	for (unsigned i = 0; i < 3; i++) {
		float bias = (cal->fields & 1) ? compass_calibration_value(cal->bias[i]) : 0;
		float scale = (cal->fields & 2) ? compass_calibration_value(cal->scale[i]) : 1;
		if (!isfinite(bias) || fabsf(bias) > 2000 || !(scale >= 0.25f && scale <= 4))
			return false;
		adjusted[i] = field[i] * scale - bias;
	}
	for (unsigned row = 0; row < 3; row++) {
		corrected[row] = adjusted[row];
		if (!(cal->fields & 4))
			continue;
		corrected[row] = 0;
		for (unsigned col = 0; col < 3; col++) {
			float coefficient = compass_calibration_value(cal->matrix[row * 3 + col]);
			if (!isfinite(coefficient) || fabsf(coefficient) > 4)
				return false;
			corrected[row] += coefficient * adjusted[col];
		}
	}
	double magnitude = compass_field_strength(corrected);
	if (!(magnitude >= 15 && magnitude <= 100))
		return false;
	memcpy(field, corrected, sizeof(corrected));
	return true;
}

static inline double compass_dot(const float a[3], const float b[3])
{
	return (double)a[0]*b[0] + (double)a[1]*b[1] + (double)a[2]*b[2];
}

static inline void compass_cross(const float a[3], const float b[3], float cross[3])
{
	cross[0] = a[1]*b[2] - a[2]*b[1];
	cross[1] = a[2]*b[0] - a[0]*b[2];
	cross[2] = a[0]*b[1] - a[1]*b[0];
}

/* A real field has a stable magnitude and inclination after removing device-fixed bias. */
static inline bool compass_fit(const struct compass_calibration *cal, struct compass_profile *profile)
{
	unsigned best = (cal->count * 2 + 2) / 3 - 1;
	bool found = false;
	uint32_t random = 0x79316c41u;
	for (unsigned trial = 0; trial < 384; trial++) {
		unsigned index[4];
		for (unsigned i = 0; i < 4; i++) {
			random ^= random << 13;
			random ^= random >> 17;
			random ^= random << 5;
			index[i] = random % cal->count;
		}
		const float *first = cal->samples[index[0]];
		float delta[3][3], cross[3][3];
		double half_squared[3];
		for (unsigned i = 0; i < 3; i++) {
			for (unsigned axis = 0; axis < 3; axis++)
				delta[i][axis] = cal->samples[index[i + 1]][axis] - first[axis];
			half_squared[i] = 0.5 * compass_dot(delta[i], delta[i]);
		}
		for (unsigned i = 0; i < 3; i++)
			compass_cross(delta[(i + 1) % 3], delta[(i + 2) % 3], cross[i]);
		double det = compass_dot(delta[0], cross[0]);
		if (fabs(det) <= 0.14 * sqrt(half_squared[0] * half_squared[1] * half_squared[2]))
			continue;
		float offset[3], bias[3];
		for (unsigned axis = 0; axis < 3; axis++) {
			offset[axis] = (half_squared[0]*cross[0][axis] + half_squared[1]*cross[1][axis] +
			    half_squared[2]*cross[2][axis]) / det;
			bias[axis] = first[axis] + offset[axis];
		}
		double radius = compass_field_strength(offset), vertical = 0;
		if (!(radius >= 20 && radius <= 85))
			continue;
		for (unsigned i = 0; i < 4; i++) {
			float corrected[3];
			for (unsigned axis = 0; axis < 3; axis++)
				corrected[axis] = cal->samples[index[i]][axis] - bias[axis];
			vertical += 0.25 * compass_dot(corrected, cal->up[index[i]]);
		}
		unsigned inliers = 0;
		float lo[3] = {1, 1, 1}, hi[3] = {-1, -1, -1};
		for (unsigned i = 0; i < cal->count; i++) {
			float corrected[3];
			for (unsigned axis = 0; axis < 3; axis++)
				corrected[axis] = cal->samples[i][axis] - bias[axis];
			if (fabs(compass_field_strength(corrected) - radius) > COMPASS_FIELD_TOLERANCE ||
			    fabs(compass_dot(corrected, cal->up[i]) - vertical) > COMPASS_FIELD_TOLERANCE)
				continue;
			inliers++;
			for (unsigned axis = 0; axis < 3; axis++) {
				lo[axis] = fminf(lo[axis], cal->up[i][axis]);
				hi[axis] = fmaxf(hi[axis], cal->up[i][axis]);
			}
		}
		if (inliers <= best || hi[0]-lo[0] < 0.75f || hi[1]-lo[1] < 0.75f || hi[2]-lo[2] < 0.75f)
			continue;
		best = inliers;
		for (unsigned axis = 0; axis < 3; axis++)
			profile->bias[axis] = bias[axis];
		profile->field_strength = radius;
		profile->vertical = vertical;
		found = true;
	}
	return found;
}

static inline bool compass_profile_apply(const struct compass_profile *profile, float field[3], const float up[3])
{
	if (!compass_profile_valid(profile))
		return false;
	float corrected[3];
	for (unsigned axis = 0; axis < 3; axis++)
		corrected[axis] = field[axis] - profile->bias[axis];
	if (!(fabs(compass_field_strength(corrected) - profile->field_strength) <= COMPASS_FIELD_TOLERANCE &&
	    fabs(compass_dot(corrected, up) - profile->vertical) <= COMPASS_FIELD_TOLERANCE))
		return false;
	memcpy(field, corrected, sizeof(corrected));
	return true;
}

static inline bool compass_calibrate(struct compass_calibration *cal, float field[3], const float accel[3],
    bool *profile_changed)
{
	double gravity = compass_field_strength(accel);
	*profile_changed = false;
	if (!(gravity >= 9.0 && gravity <= 10.6) || !isfinite(compass_field_strength(field)))
		return false;
	float up[3];
	for (unsigned axis = 0; axis < 3; axis++)
		up[axis] = accel[axis] / gravity;
	if (compass_profile_apply(&cal->profile, field, up))
		return true;
	for (unsigned i = 0; i < cal->count; i++) {
		float delta[3];
		for (unsigned axis = 0; axis < 3; axis++)
			delta[axis] = field[axis] - cal->samples[i][axis];
		if (compass_field_strength(delta) < 5 && compass_dot(up, cal->up[i]) > 0.99)
			return false;
	}
	memcpy(cal->samples[cal->next], field, sizeof(cal->samples[0]));
	memcpy(cal->up[cal->next], up, sizeof(up));
	cal->next = (cal->next + 1) % COMPASS_CALIBRATION_SAMPLES;
	if (cal->count < COMPASS_CALIBRATION_SAMPLES)
		cal->count++;
	struct compass_profile candidate;
	if (cal->count < 16 || !compass_fit(cal, &candidate) || !compass_profile_apply(&candidate, field, up))
		return false;
	cal->profile = candidate;
	cal->count = cal->next = 0;
	*profile_changed = true;
	return true;
}

/* Project the device edge onto the east/north plane of the SSC reference frame. */
static inline bool compass_heading(const float q[4], double edge_x, double edge_y, double *degrees)
{
	double x = q[0], y = q[1], z = q[2], w = q[3];
	double norm = x*x + y*y + z*z + w*w;
	if (!isfinite(norm) || fabs(norm - 1) > 0.02) {
		return false;
	}
	double east = edge_x * (1 - 2*(y*y + z*z)/norm) + edge_y * (2*(x*y + w*z)/norm);
	double north = edge_x * (2*(x*y - w*z)/norm) + edge_y * (1 - 2*(x*x + z*z)/norm);
	if (east*east + north*north < 0.01) {
		return false;
	}
	double heading = atan2(east, north) * (180.0 / 3.14159265358979323846);
	*degrees = heading < 0 ? heading + 360 : heading;
	return true;
}

/* A calibrated magnetometer can give north before the fused stream calibrates. */
static inline bool compass_field_heading(const float field[3], const float accel[3],
    double edge_x, double edge_y, double *degrees)
{
	double up_length = hypot(hypot(accel[0], accel[1]), accel[2]);
	if (!(up_length >= 7.5 && up_length <= 12.0)) {
		return false;
	}
	double ux = accel[0]/up_length, uy = accel[1]/up_length, uz = accel[2]/up_length;
	double vertical = field[0]*ux + field[1]*uy + field[2]*uz;
	double nx = field[0] - vertical*ux, ny = field[1] - vertical*uy, nz = field[2] - vertical*uz;
	double horizontal = nx*nx + ny*ny + nz*nz;
	double edge_vertical = edge_x*ux + edge_y*uy;
	if (!isfinite(horizontal) || horizontal < 1 || fabs(edge_vertical) > 0.995) {
		return false;
	}
	double east = edge_x*(ny*uz - nz*uy) + edge_y*(nz*ux - nx*uz);
	double north = edge_x*nx + edge_y*ny;
	double heading = atan2(east, north) * (180.0 / 3.14159265358979323846);
	*degrees = heading < 0 ? heading + 360 : heading;
	return true;
}

#endif
