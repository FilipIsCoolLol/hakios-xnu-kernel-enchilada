#include "../userland/src/compass_heading.h"
#include <assert.h>
#include <stddef.h>

static uint32_t float_bits(float value)
{
	uint32_t bits;
	memcpy(&bits, &value, sizeof(bits));
	return bits;
}

static void rotate_phone(struct compass_calibration *cal, const float bias[3], bool add_interference)
{
	unsigned pose = 0;
	bool changed, learned = false;
	for (int x = -1; x <= 1; x++) {
		for (int y = -1; y <= 1; y++) {
			for (int z = -1; z <= 1; z++) {
				if (x == 0 && y == 0 && z == 0)
					continue;
				float direction[3] = {x, y, z}, horizontal[3];
				const float axis[3] = {x == 0 && y == 0, 0, x != 0 || y != 0};
				compass_cross(axis, direction, horizontal);
				double a = 9.8 / compass_field_strength(direction);
				double m = 40 / compass_field_strength(horizontal);
				float gravity[3] = {x*a, y*a, z*a};
				float field[3] = {bias[0] + horizontal[0]*m - 25*x*a/9.8,
				    bias[1] + horizontal[1]*m - 25*y*a/9.8, bias[2] + horizontal[2]*m - 25*z*a/9.8};
				if (add_interference && pose++ % 5 == 0) {
					float interference[3] = {field[0] + 170, field[1] - 140, field[2] + 220};
					assert(!compass_calibrate(cal, interference, gravity, &changed));
					assert(!changed);
				}
				(void)compass_calibrate(cal, field, gravity, &changed);
				learned |= changed;
			}
		}
	}
	assert(learned);
}

int main(void)
{
	assert(compass_heading_usable(0, 0, 0));
	assert(compass_heading_usable(359.9, 60, 1));
	assert(!compass_heading_usable(-1, 0, 0));
	assert(!compass_heading_usable(360, 0, 0));
	assert(!compass_heading_usable(NAN, 0, 0));
	assert(!compass_heading_usable(20, INFINITY, 0));
	assert(!compass_heading_usable(20, -1, 0));
	assert(!compass_heading_usable(20, 1, 2));
	const float half = 0.7071067812f;
	const struct {
		float q[4];
		double x, y, expected;
	} cases[] = {
		{{0, 0, 0, 1}, 0, 1, 0},
		{{0, 0, half, half}, 0, 1, 90},
		{{0, 0, 1, 0}, 0, 1, 180},
		{{0, 0, -half, half}, 0, 1, 270},
		{{0, 0, -half, -half}, 0, 1, 90},
		{{0, 0, 0, 1}, 1, 0, 90},
		{{0, 0, 0, 1}, -1, 0, 270},
	};
	double result;
	for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
		assert(compass_heading(cases[i].q, cases[i].x, cases[i].y, &result));
		assert(fabs(result - cases[i].expected) < 0.01);
	}
	assert(!compass_heading((float[4]){half, 0, 0, half}, 0, 1, &result));
	assert(!compass_heading((float[4]){0, 0, NAN, 0}, 0, 1, &result));
	assert(!compass_heading((float[4]){0}, 0, 1, &result));
	assert(compass_field_heading((float[3]){0, 20, -40}, (float[3]){0, 0, 9.8f}, 0, 1, &result));
	assert(fabs(result) < 0.01);
	assert(compass_field_heading((float[3]){-20, 0, -40}, (float[3]){0, 0, 9.8f}, 0, 1, &result));
	assert(fabs(result - 90) < 0.01);
	assert(compass_field_heading((float[3]){0, 15, -15}, (float[3]){0, 6.93f, 6.93f}, 0, 1, &result));
	assert(fabs(result) < 0.01);
	assert(!compass_field_heading((float[3]){0, 0, 40}, (float[3]){0, 0, 9.8f}, 0, 1, &result));
	assert(!compass_field_heading((float[3]){0, 20, 0}, (float[3]){0, 0, 23}, 0, 1, &result));

	struct compass_hub_calibration hub = {
		.version = 1, .accuracy = 3, .fields = 7,
		.bias = {float_bits(50), float_bits(-60), float_bits(-80)},
		.scale = {float_bits(2), float_bits(1), float_bits(0.5f)},
		.matrix = {0, float_bits(-1), 0, float_bits(1), 0, 0, 0, 0, float_bits(1)},
	};
	float hub_field[3] = {35, -90, -100};
	assert(compass_hub_correct(&hub, hub_field));
	assert(hub_field[0] == 30 && hub_field[1] == 20 && hub_field[2] == 30);
	float rejected[3] = {300, -90, -100};
	assert(!compass_hub_correct(&hub, rejected));
	assert(rejected[0] == 300 && rejected[1] == -90 && rejected[2] == -100);
	hub.fields = 1;
	assert(compass_hub_correct(&hub, (float[3]){50, -30, -80}));
	hub.accuracy = 0;
	assert(!compass_hub_correct(&hub, (float[3]){50, -30, -80}));
	hub.accuracy = 3;
	hub.bias[0] = float_bits(NAN);
	assert(!compass_hub_correct(&hub, (float[3]){50, -30, -80}));

	struct compass_calibration flat = { 0 }, cal = { 0 };
	const float face_up[3] = {0, 0, 9.8f};
	bool changed;
	for (unsigned i = 0; i < 32; i++) {
		double angle = i * 6.28318530718 / 32;
		float field[3] = {105 + 46 * cos(angle), -80 + 46 * sin(angle), -220};
		assert(!compass_calibrate(&flat, field, face_up, &changed));
		assert(!changed);
	}
	rotate_phone(&cal, (float[3]){105, -80, -220}, true);
	float north[3] = {105, -40, -245};
	struct compass_calibration next_launch = {.profile = cal.profile};
	assert(compass_calibrate(&next_launch, north, face_up, &changed));
	assert(!changed && next_launch.count == 0);
	assert(compass_field_heading(north, face_up, 0, 1, &result));
	assert(fmin(result, 360 - result) < 5);
	assert(!compass_calibrate(&cal, (float[3]){105, -34, -65}, face_up, &changed));
	assert(!changed);
	rotate_phone(&cal, (float[3]){60, 350, 10}, false);
	float east[3] = {20, 350, -15};
	assert(compass_calibrate(&cal, east, face_up, &changed));
	assert(compass_field_heading(east, face_up, 0, 1, &result));
	assert(fabs(result - 90) < 5);
	assert(!compass_profile_valid(&(struct compass_profile){.bias = {NAN, 0, 0}, .field_strength = 40}));
}
