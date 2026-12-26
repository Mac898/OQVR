#version 450
// SPDX-License-Identifier: GPL-3.0-or-later
// A world-locked sky: 10 degree latitude/longitude lines, the horizon (cyan), a yellow ring of 5 degrees
// radius around world forward (-z), and a view-locked marker in each view's top-left corner (left eye red,
// right eye green). With mode.x = 1 (--align) each view also gets, locked to the
// view near its centre, an up arrow and the eye's letter (L red, R green): a swapped eye, a wrong rotation or
// a mirror shows as the wrong letter, a down arrow or a mirrored letter. Also in that mode: an orange cross in a
// ring 2 m ahead, world-locked and ray-cast from each eye's own position, so its two images carry the disparity
// of 2 m (they fuse when the per-eye views converge correctly).
// With mode.x = 2 (--depth) the scene is a depth test, world-locked around obj_pos (the eyes' midpoint at the
// first frame, head height): a floor 1.6 m below with a 1 m grid, an A4 sheet at 0.5 m, a 0.3 m checkerboard at
// 1 m, the orange cross at 2 m, a door at 5 m and a 1.8 m post at 10 m, over the sky (infinity). Every object is
// ray-cast from the eye's own position (the swept eye separation) along the eye's own view (the swept per-eye
// turn), so the client alone sets what is being tested.
// In both modes a text line (the swept value, packed as 5-bit glyph codes in r0.w and r1.w) and the seconds left
// (r2.w) are drawn as if at infinity, at fixed directions from the head, in light blue on a dark box.
layout(location = 0) out vec4 o_color;

layout(push_constant) uniform PC
{
	vec4 r0, r1, r2; // rows of the view-to-world rotation; w: text glyphs 0-3, 4-7, the countdown's 0-3
	vec4 tan_lrud;   // tan of the left, right, up, down FOV angles
	vec4 misc;       // eye (0 left, 1 right), time in seconds, width, height
	vec4 mode;       // x: 0 scene, 1 alignment markers, 2 depth scene
	vec4 eye_pos;    // the eye's position (world)
	vec4 obj_pos;    // align: the 2 m object's centre; depth: the eyes' midpoint at the first frame (world)
} pc;

// 3x5 glyphs, rows top to bottom, 3 bits each (the high bit is the left column): space, 0-9, - + . I P D X Y V S.
const int FONT[21] = int[21](0, 31599, 11415, 29671, 29647, 23497, 31183, 31215, 29257, 31727, 31695, 448, 1488, 2,
                             29847, 27556, 27502, 23213, 23186, 23402, 31183);

float box(vec2 p, vec2 a, vec2 b)
{
	return (p.x >= a.x && p.x <= b.x && p.y >= a.y && p.y <= b.y) ? 1.0 : 0.0;
}

float seg(vec2 p, vec2 a, vec2 b, float w)
{
	vec2 pa = p - a, ba = b - a;
	float h = clamp(dot(pa, ba) / dot(ba, ba), 0.0, 1.0);
	return length(pa - ba * h) <= w ? 1.0 : 0.0;
}

// The eye markers in view uv (u right, v down).
float eye_marker(vec2 uv, bool left)
{
	float m = 0.0;
	// Up arrow: a triangle with its tip up, and a stem.
	vec2 q = uv - vec2(0.5, 0.22);
	if (q.y >= 0.0 && q.y <= 0.09 && abs(q.x) <= q.y * 0.5) {
		m = 1.0;
	}
	m = max(m, box(uv, vec2(0.49, 0.31), vec2(0.51, 0.40)));
	// The letter, 0.12 wide and 0.16 high, stroke 0.02.
	vec2 a = vec2(0.44, 0.58), b = vec2(0.56, 0.74);
	float s = 0.02;
	m = max(m, box(uv, a, vec2(a.x + s, b.y)));
	if (left) {
		m = max(m, box(uv, vec2(a.x, b.y - s), b));
	} else {
		float ym = 0.66;
		m = max(m, box(uv, a, vec2(b.x - 0.02, a.y + s)));
		m = max(m, box(uv, vec2(a.x, ym - s * 0.5), vec2(b.x - 0.02, ym + s * 0.5)));
		m = max(m, box(uv, vec2(b.x - s, a.y), vec2(b.x, ym)));
		m = max(m, seg(uv, vec2(a.x + 0.04, ym), vec2(b.x - 0.005, b.y - 0.005), s * 0.5));
	}
	return m;
}

int glyph_at(float a, float b, int i)
{
	int v = int(i < 4 ? a : b);
	return (v >> (5 * (i & 3))) & 31;
}

// A text line of up to 8 glyphs (a, b packed), centred on c, glyph pixel s, in head tangents p: 1 = ink,
// 0.5 = its dark box, 0 = outside.
float text(vec2 p, vec2 c, float s, float a, float b)
{
	int n = 0;
	for (int i = 0; i < 8; i++) {
		if (glyph_at(a, b, i) != 0) {
			n = i + 1;
		}
	}
	if (n == 0) {
		return 0.0;
	}
	float w = float(n) * 4.0 * s - s;
	float x0 = c.x - 0.5 * w, y0 = c.y + 2.5 * s;
	if (p.x < x0 - s || p.x > x0 + w + s || p.y < c.y - 3.5 * s || p.y > c.y + 3.5 * s) {
		return 0.0;
	}
	int col = int(floor((p.x - x0) / s)), row = int(floor((y0 - p.y) / s));
	int i = col / 4, cx = col - 4 * i;
	if (p.x < x0 || i >= n || cx > 2 || row < 0 || row > 4) {
		return 0.5;
	}
	int g = glyph_at(a, b, i);
	return ((FONT[g] >> ((4 - row) * 3 + (2 - cx))) & 1) != 0 ? 1.0 : 0.5;
}

// The ray e + t d against the plane z = z0: t (or -1) and the hit's (x, y).
float plane_z(vec3 e, vec3 d, float z0, out vec2 q)
{
	q = vec2(0.0);
	if (abs(d.z) < 1e-5) {
		return -1.0;
	}
	float t = (z0 - e.z) / d.z;
	q = e.xy + t * d.xy;
	return t;
}

// The depth scene: the nearest hit's colour into col; returns true if something was hit.
bool depth_scene(vec3 e, vec3 d, inout vec3 col)
{
	vec3 A = pc.obj_pos.xyz;
	float floor_y = A.y - 1.6;
	float best = 1e9;
	vec2 q;
	float t;

	// The floor, a 1 m grid (every 5 m brighter), lines 2 cm wide. The derivatives are taken outside any
	// per-pixel branch (the caller's branch is on a push constant).
	t = (floor_y - e.y) / min(d.y, -1e-4);
	vec2 f = e.xz + t * d.xz - A.xz;
	vec2 fw = max(fwidth(f), vec2(1e-4));
	if (d.y < -1e-4) {
		if (t > 0.0 && t < 200.0) {
			vec2 g = abs(fract(f + 0.5) - 0.5);
			vec2 g5 = abs(fract(f / 5.0 + 0.5) - 0.5) * 5.0;
			float l1 = 1.0 - smoothstep(0.01, 0.01 + 1.5 * max(fw.x, fw.y), min(g.x, g.y));
			float l5 = 1.0 - smoothstep(0.02, 0.02 + 1.5 * max(fw.x, fw.y), min(g5.x, g5.y));
			float fade = clamp(1.0 - t / 60.0, 0.0, 1.0);
			col = mix(vec3(0.16, 0.14, 0.12), vec3(0.50), l1 * fade);
			col = mix(col, vec3(0.80), l5 * fade);
			best = t;
		}
	}
	// The post at 10 m: 0.3 m wide, 1.8 m tall, white bands every 0.5 m.
	t = plane_z(e, d, A.z - 10.0, q);
	if (t > 0.0 && t < best && abs(q.x - (A.x + 1.5)) < 0.15 && q.y > floor_y && q.y < floor_y + 1.8) {
		float h = q.y - floor_y;
		bool band = abs(fract(h / 0.5 + 0.5) - 0.5) * 0.5 < 0.025;
		col = band ? vec3(0.95) : vec3(0.30, 0.45, 0.70);
		best = t;
	}
	// The door at 5 m: 0.9 x 2.0 m standing on the floor, a 5 cm frame and a knob.
	t = plane_z(e, d, A.z - 5.0, q);
	if (t > 0.0 && t < best && abs(q.x - (A.x - 1.3)) < 0.45 && q.y > floor_y && q.y < floor_y + 2.0) {
		vec2 r = vec2(q.x - (A.x - 1.3), q.y - floor_y);
		bool frame = abs(r.x) > 0.40 || r.y > 1.95;
		bool knob = length(r - vec2(0.32, 1.0)) < 0.035;
		col = knob ? vec3(0.95, 0.85, 0.30) : (frame ? vec3(0.75, 0.62, 0.45) : vec3(0.45, 0.28, 0.15));
		best = t;
	}
	// The orange cross at 2 m (as in the alignment mode).
	t = plane_z(e, d, A.z - 2.0, q);
	if (t > 0.0 && t < best) {
		vec2 r = q - A.xy;
		if ((abs(r.x) < 0.2 && abs(r.y) < 0.006) || (abs(r.y) < 0.2 && abs(r.x) < 0.006) ||
		    abs(length(r) - 0.12) < 0.004) {
			col = vec3(1.0, 0.3, 0.0);
			best = t;
		}
	}
	// A 0.3 m checkerboard (5 cm squares) at 1 m.
	t = plane_z(e, d, A.z - 1.0, q);
	if (t > 0.0 && t < best) {
		vec2 r = q - vec2(A.x + 0.30, A.y - 0.18);
		if (abs(r.x) < 0.15 && abs(r.y) < 0.15) {
			ivec2 k = ivec2(floor((r + 0.15) / 0.05));
			col = ((k.x + k.y) & 1) == 0 ? vec3(0.88) : vec3(0.12);
			best = t;
		}
	}
	// An A4 sheet (0.210 x 0.297 m) at 0.5 m: white, an 8 mm dark border, a thin cross in the middle.
	t = plane_z(e, d, A.z - 0.5, q);
	if (t > 0.0 && t < best) {
		vec2 r = q - vec2(A.x - 0.22, A.y - 0.17);
		if (abs(r.x) < 0.105 && abs(r.y) < 0.1485) {
			bool border = abs(r.x) > 0.097 || abs(r.y) > 0.1405;
			bool cross = (abs(r.x) < 0.0015 && abs(r.y) < 0.03) || (abs(r.y) < 0.0015 && abs(r.x) < 0.03);
			col = (border || cross) ? vec3(0.10) : vec3(0.92);
			best = t;
		}
	}
	return best < 1e9;
}

void main()
{
	vec2 uv = gl_FragCoord.xy / pc.misc.zw;
	float tx = mix(pc.tan_lrud.x, pc.tan_lrud.y, uv.x);
	float ty = mix(pc.tan_lrud.z, pc.tan_lrud.w, uv.y);
	vec3 dv = normalize(vec3(tx, ty, -1.0));
	vec3 d = vec3(dot(pc.r0.xyz, dv), dot(pc.r1.xyz, dv), dot(pc.r2.xyz, dv));

	float lat = degrees(asin(clamp(d.y, -1.0, 1.0)));
	float lon = degrees(atan(d.x, -d.z));
	float px = max(fwidth(lat), 1e-4);

	vec3 col = d.y >= 0.0 ? vec3(0.10, 0.12, 0.20) : vec3(0.14, 0.11, 0.08);

	float glat = abs(fract(lat / 10.0 + 0.5) - 0.5) * 10.0;
	float glon = abs(fract(lon / 10.0 + 0.5) - 0.5) * 10.0 * cos(radians(lat));
	float grid = 1.0 - smoothstep(0.7 * px, 1.7 * px, min(glat, glon));
	col = mix(col, vec3(0.55), grid);

	float horizon = 1.0 - smoothstep(1.5 * px, 3.0 * px, abs(lat));
	col = mix(col, vec3(0.0, 0.8, 0.9), horizon);

	float ang = degrees(acos(clamp(-d.z, -1.0, 1.0)));
	float ring = 1.0 - smoothstep(2.0 * px, 4.0 * px, abs(ang - 5.0));
	col = mix(col, vec3(1.0, 0.9, 0.0), ring);

	if (pc.mode.x > 1.5) {
		depth_scene(pc.eye_pos.xyz, d, col);
	} else if (pc.mode.x > 0.5 && d.z < -0.05) {
		// The object: a cross (arms 0.2 m, 0.012 m thick) in a ring (0.12 m radius) on the plane z = obj.z.
		float t = (pc.obj_pos.z - pc.eye_pos.z) / d.z;
		vec2 q = pc.eye_pos.xy + t * d.xy - pc.obj_pos.xy;
		float o = 0.0;
		if ((abs(q.x) < 0.2 && abs(q.y) < 0.006) || (abs(q.y) < 0.2 && abs(q.x) < 0.006)) {
			o = 1.0;
		}
		if (abs(length(q) - 0.12) < 0.004) {
			o = 1.0;
		}
		col = mix(col, vec3(1.0, 0.3, 0.0), o);
	}

	if (pc.mode.x > 0.5 && pc.mode.x < 1.5) {
		bool left = pc.misc.x < 0.5;
		float m = eye_marker(uv, left);
		col = mix(col, left ? vec3(1.0, 0.16, 0.16) : vec3(0.16, 1.0, 0.16), m);
	}

	// The text: the swept value below straight ahead and the seconds left above it (depth), or the seconds
	// left up and to the right (align, clear of the arrow, letter and crosses); in head tangents (the pose is
	// fixed in these modes), so both eyes' copies fuse as if at infinity.
	if (pc.mode.x > 0.5 && d.z < -0.2) {
		vec2 h = d.xy / -d.z;
		float s = 0.012;
		bool depth = pc.mode.x > 1.5;
		float m = max(depth ? text(h, vec2(0.0, -0.32), s, pc.r0.w, pc.r1.w) : 0.0,
		              text(h, depth ? vec2(0.0, 0.30) : vec2(0.32, 0.12), s, pc.r2.w, 0.0));
		if (m > 0.0) {
			col = m > 0.75 ? vec3(0.55, 0.90, 1.0) : col * 0.25;
		}
	}

	if (uv.x < 0.06 && uv.y < 0.06) {
		col = pc.misc.x < 0.5 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0);
	}
	o_color = vec4(col, 1.0);
}
