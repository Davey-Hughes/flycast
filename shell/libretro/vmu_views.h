/*
    This file is part of Flycast.

    Flycast is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 2 of the License, or
    (at your option) any later version.

    Flycast is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with Flycast.  If not, see <https://www.gnu.org/licenses/>.
 */
#pragma once

#include <cstddef>
#include <cstdint>

#include "libretro.h"

struct VmuPortInput
{
	bool slot1HasVmu = false;
	bool written = false;
	const uint8_t *monoPixels = nullptr; // 48 * 32 bottom-up bytes when written == true
	uint8_t onR = 0, onG = 0, onB = 0;
	uint8_t offR = 0, offG = 0, offB = 0;
};

struct VmuViewsTestAccess;

class VmuViews
{
public:
	static constexpr unsigned kPortCount = 4;
	static constexpr unsigned kWidth = 48;
	static constexpr unsigned kHeight = 32;

	void reset();
	bool isActive() const { return active; }

	// Queries GET_VIDEO_VIEWS_STATUS; returns true if isActive() changed.
	bool updateStatus(retro_environment_t environ_cb, bool isConsole);

	// Submits or clears the views map before video_cb().
	void submitMap(retro_environment_t environ_cb,
	               int fbWidth, int fbHeight, float fbAspectRatio,
	               const VmuPortInput ports[kPortCount]);

	static unsigned nextSerial(unsigned current)
	{
		unsigned next = current + 1u;
		return next == 0u ? 1u : next;
	}

private:
	friend struct VmuViewsTestAccess;

	struct OpenLend
	{
		void *data = nullptr;
		size_t pitch = 0;
	};

	struct PortState
	{
		bool frontendHasImage = false;
		unsigned lastSerial = 0;
		uint8_t lastMono[kWidth * kHeight] = {};
		uint32_t lastOnPixel = 0;
		uint32_t lastOffPixel = 0;
		OpenLend openLend;
		uint32_t fallbackBuf[kWidth * kHeight] = {};
	};

	bool active = false;
	bool mapActive = false;
	PortState portState[kPortCount];
};
