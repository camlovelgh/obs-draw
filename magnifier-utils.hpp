#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

enum MagnifierShape : int {
	MAGNIFIER_SHAPE_RECTANGLE = 0,
	MAGNIFIER_SHAPE_ROUNDED_RECT = 1,
	MAGNIFIER_SHAPE_CIRCLE = 2,
	MAGNIFIER_SHAPE_ELLIPSE = 3,
	MAGNIFIER_SHAPE_CAPSULE = 4,
	MAGNIFIER_SHAPE_DIAMOND = 5,
	MAGNIFIER_SHAPE_HEXAGON = 6,
	MAGNIFIER_SHAPE_FREEHAND = 7,
	MAGNIFIER_SHAPE_FULLSCREEN = 8,
	MAGNIFIER_SHAPE_COUNT = 9,
};

enum MagnifierDragMode : int {
	MAGNIFIER_DRAG_NONE = 0,
	MAGNIFIER_DRAG_CREATE = 1,
	MAGNIFIER_DRAG_MOVE = 2,
	MAGNIFIER_DRAG_RESIZE_TL = 3,
	MAGNIFIER_DRAG_RESIZE_T = 4,
	MAGNIFIER_DRAG_RESIZE_TR = 5,
	MAGNIFIER_DRAG_RESIZE_R = 6,
	MAGNIFIER_DRAG_RESIZE_BR = 7,
	MAGNIFIER_DRAG_RESIZE_B = 8,
	MAGNIFIER_DRAG_RESIZE_BL = 9,
	MAGNIFIER_DRAG_RESIZE_L = 10,
};

struct MagnifierRect {
	int left = 0;
	int top = 0;
	int right = 0;
	int bottom = 0;

	int width() const { return right - left; }
	int height() const { return bottom - top; }
	bool isValidSelection() const { return width() >= 2 && height() >= 2; }
};

struct MagnifierNormalizedRegion {
	float centerX = 0.5f;
	float centerY = 0.5f;
	float minX = 0.5f;
	float minY = 0.5f;
	float maxX = 0.5f;
	float maxY = 0.5f;
};

inline int ClampMagnifierCoord(int value, int minVal, int maxVal)
{
	return (std::max)(minVal, (std::min)(value, maxVal));
}

inline int ClampMagnifierShape(int shape)
{
	if (shape < 0 || shape >= MAGNIFIER_SHAPE_COUNT)
		return MAGNIFIER_SHAPE_RECTANGLE;
	return shape;
}

inline bool ShapeForcesProportional(int shape)
{
	return shape == MAGNIFIER_SHAPE_CIRCLE;
}

inline MagnifierRect BuildMagnifierDragRect(int startX, int startY, int endX, int endY, uint32_t canvasWidth,
					    uint32_t canvasHeight, bool proportional)
{
	const int maxW = canvasWidth > 0 ? int(canvasWidth) : 1;
	const int maxH = canvasHeight > 0 ? int(canvasHeight) : 1;

	const int sx = ClampMagnifierCoord(startX, 0, maxW);
	const int sy = ClampMagnifierCoord(startY, 0, maxH);
	int ex = ClampMagnifierCoord(endX, 0, maxW);
	int ey = ClampMagnifierCoord(endY, 0, maxH);

	if (proportional) {
		const int dx = ex - sx;
		const int dy = ey - sy;
		const int signX = dx >= 0 ? 1 : -1;
		const int signY = dy >= 0 ? 1 : -1;
		int side = (std::max)(std::abs(dx), std::abs(dy));
		const int maxExtentX = signX > 0 ? (maxW - sx) : sx;
		const int maxExtentY = signY > 0 ? (maxH - sy) : sy;
		side = (std::min)(side, (std::min)(maxExtentX, maxExtentY));
		ex = sx + signX * side;
		ey = sy + signY * side;
	}

	MagnifierRect rect;
	rect.left = (std::min)(sx, ex);
	rect.right = (std::max)(sx, ex);
	rect.top = (std::min)(sy, ey);
	rect.bottom = (std::max)(sy, ey);
	return rect;
}

inline MagnifierDragMode HitTestMagnifierRegion(const MagnifierRect &rect, int x, int y, int handleTolerance)
{
	if (!rect.isValidSelection())
		return MAGNIFIER_DRAG_CREATE;

	const int tol = (std::max)(handleTolerance, 2);
	const int cx = (rect.left + rect.right) / 2;
	const int cy = (rect.top + rect.bottom) / 2;

	auto nearPt = [tol](int ax, int ay, int bx, int by) {
		return std::abs(ax - bx) <= tol && std::abs(ay - by) <= tol;
	};

	if (nearPt(x, y, rect.left, rect.top))
		return MAGNIFIER_DRAG_RESIZE_TL;
	if (nearPt(x, y, rect.right, rect.top))
		return MAGNIFIER_DRAG_RESIZE_TR;
	if (nearPt(x, y, rect.right, rect.bottom))
		return MAGNIFIER_DRAG_RESIZE_BR;
	if (nearPt(x, y, rect.left, rect.bottom))
		return MAGNIFIER_DRAG_RESIZE_BL;
	if (nearPt(x, y, cx, rect.top) || (x >= rect.left && x <= rect.right && std::abs(y - rect.top) <= tol))
		return MAGNIFIER_DRAG_RESIZE_T;
	if (nearPt(x, y, cx, rect.bottom) || (x >= rect.left && x <= rect.right && std::abs(y - rect.bottom) <= tol))
		return MAGNIFIER_DRAG_RESIZE_B;
	if (nearPt(x, y, rect.left, cy) || (y >= rect.top && y <= rect.bottom && std::abs(x - rect.left) <= tol))
		return MAGNIFIER_DRAG_RESIZE_L;
	if (nearPt(x, y, rect.right, cy) || (y >= rect.top && y <= rect.bottom && std::abs(x - rect.right) <= tol))
		return MAGNIFIER_DRAG_RESIZE_R;

	if (x >= rect.left && x <= rect.right && y >= rect.top && y <= rect.bottom)
		return MAGNIFIER_DRAG_MOVE;

	return MAGNIFIER_DRAG_CREATE;
}

inline MagnifierRect MoveMagnifierRect(const MagnifierRect &initial, int deltaX, int deltaY, uint32_t canvasWidth,
				       uint32_t canvasHeight)
{
	const int maxW = canvasWidth > 0 ? int(canvasWidth) : 1;
	const int maxH = canvasHeight > 0 ? int(canvasHeight) : 1;
	const int w = (std::min)(initial.width(), maxW);
	const int h = (std::min)(initial.height(), maxH);

	int newLeft = ClampMagnifierCoord(initial.left + deltaX, 0, maxW - w);
	int newTop = ClampMagnifierCoord(initial.top + deltaY, 0, maxH - h);

	return MagnifierRect{newLeft, newTop, newLeft + w, newTop + h};
}

inline MagnifierRect ResizeMagnifierRect(const MagnifierRect &initial, MagnifierDragMode mode, int curX, int curY,
					 uint32_t canvasWidth, uint32_t canvasHeight, bool proportional,
					 int minExtent = 8)
{
	const int maxW = canvasWidth > 0 ? int(canvasWidth) : 1;
	const int maxH = canvasHeight > 0 ? int(canvasHeight) : 1;
	const int minSize = (std::max)(minExtent, 2);

	if (proportional) {
		switch (mode) {
		case MAGNIFIER_DRAG_RESIZE_TL:
			return BuildMagnifierDragRect(initial.right, initial.bottom, curX, curY, canvasWidth,
						      canvasHeight, true);
		case MAGNIFIER_DRAG_RESIZE_TR:
			return BuildMagnifierDragRect(initial.left, initial.bottom, curX, curY, canvasWidth,
						      canvasHeight, true);
		case MAGNIFIER_DRAG_RESIZE_BR:
			return BuildMagnifierDragRect(initial.left, initial.top, curX, curY, canvasWidth, canvasHeight,
						      true);
		case MAGNIFIER_DRAG_RESIZE_BL:
			return BuildMagnifierDragRect(initial.right, initial.top, curX, curY, canvasWidth, canvasHeight,
						      true);
		default:
			break;
		}
	}

	int left = initial.left;
	int right = initial.right;
	int top = initial.top;
	int bottom = initial.bottom;

	const int cx = ClampMagnifierCoord(curX, 0, maxW);
	const int cy = ClampMagnifierCoord(curY, 0, maxH);

	if (mode == MAGNIFIER_DRAG_RESIZE_TL || mode == MAGNIFIER_DRAG_RESIZE_L || mode == MAGNIFIER_DRAG_RESIZE_BL) {
		left = (std::min)(cx, right - minSize);
		left = (std::max)(left, 0);
	}
	if (mode == MAGNIFIER_DRAG_RESIZE_TR || mode == MAGNIFIER_DRAG_RESIZE_R || mode == MAGNIFIER_DRAG_RESIZE_BR) {
		right = (std::max)(cx, left + minSize);
		right = (std::min)(right, maxW);
	}
	if (mode == MAGNIFIER_DRAG_RESIZE_TL || mode == MAGNIFIER_DRAG_RESIZE_T || mode == MAGNIFIER_DRAG_RESIZE_TR) {
		top = (std::min)(cy, bottom - minSize);
		top = (std::max)(top, 0);
	}
	if (mode == MAGNIFIER_DRAG_RESIZE_BL || mode == MAGNIFIER_DRAG_RESIZE_B || mode == MAGNIFIER_DRAG_RESIZE_BR) {
		bottom = (std::max)(cy, top + minSize);
		bottom = (std::min)(bottom, maxH);
	}

	if (proportional) {
		const int centerX = (left + right) / 2;
		const int centerY = (top + bottom) / 2;
		int side = (mode == MAGNIFIER_DRAG_RESIZE_L || mode == MAGNIFIER_DRAG_RESIZE_R) ? (right - left)
												: (bottom - top);
		side = (std::max)(side, minSize);
		const int half = side / 2;
		left = ClampMagnifierCoord(centerX - half, 0, maxW - side);
		top = ClampMagnifierCoord(centerY - half, 0, maxH - side);
		right = left + side;
		bottom = top + side;
	}

	return MagnifierRect{left, top, right, bottom};
}

inline MagnifierNormalizedRegion ComputeMagnifierNormalizedRegion(const MagnifierRect &rect, uint32_t canvasWidth,
								  uint32_t canvasHeight)
{
	const float w = canvasWidth > 0 ? float(canvasWidth) : 1.0f;
	const float h = canvasHeight > 0 ? float(canvasHeight) : 1.0f;

	MagnifierNormalizedRegion out;
	out.minX = (std::max)(0.0f, (std::min)(1.0f, float(rect.left) / w));
	out.minY = (std::max)(0.0f, (std::min)(1.0f, float(rect.top) / h));
	out.maxX = (std::max)(0.0f, (std::min)(1.0f, float(rect.right) / w));
	out.maxY = (std::max)(0.0f, (std::min)(1.0f, float(rect.bottom) / h));
	out.centerX = (out.minX + out.maxX) * 0.5f;
	out.centerY = (out.minY + out.maxY) * 0.5f;
	return out;
}

inline MagnifierRect ScaleMagnifierRect(const MagnifierRect &rect, uint32_t oldWidth, uint32_t oldHeight,
					uint32_t newWidth, uint32_t newHeight)
{
	if (!oldWidth || !oldHeight || !newWidth || !newHeight ||
	    (oldWidth == newWidth && oldHeight == newHeight)) {
		return rect;
	}
	const double scaleX = double(newWidth) / double(oldWidth);
	const double scaleY = double(newHeight) / double(oldHeight);
	MagnifierRect scaled;
	scaled.left = ClampMagnifierCoord(int(std::lround(rect.left * scaleX)), 0, int(newWidth));
	scaled.right = ClampMagnifierCoord(int(std::lround(rect.right * scaleX)), 0, int(newWidth));
	scaled.top = ClampMagnifierCoord(int(std::lround(rect.top * scaleY)), 0, int(newHeight));
	scaled.bottom = ClampMagnifierCoord(int(std::lround(rect.bottom * scaleY)), 0, int(newHeight));
	return scaled;
}

inline float StepMagnifierZoom(float current, float target, float speed, float seconds)
{
	const float clampedTarget = (std::max)(target, 1.0f);
	const float clampedSpeed = (std::max)(speed, 0.01f);
	const float dt = (std::max)(seconds, 0.0f);
	const float delta = dt * clampedSpeed;
	if (std::abs(clampedTarget - current) <= delta)
		return clampedTarget;
	return clampedTarget > current ? (current + delta) : (std::max)(1.0f, current - delta);
}
