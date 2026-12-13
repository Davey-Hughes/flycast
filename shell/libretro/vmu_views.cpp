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
#include "vmu_views.h"

#include <cstring>

namespace
{

constexpr unsigned kRequiredStatusFlags =
	RETRO_VIDEO_VIEWS_STATUS_PRESENTS |
	RETRO_VIDEO_VIEWS_STATUS_SCREENS |
	RETRO_VIDEO_VIEWS_STATUS_IMAGES;

constexpr unsigned kVmuScreenFlags =
	RETRO_VIDEO_SCREEN_FLAG_NO_INPUT |
	RETRO_VIDEO_SCREEN_FLAG_SHARP |
	RETRO_VIDEO_SCREEN_FLAG_NO_SHADER |
	RETRO_VIDEO_SCREEN_FLAG_PRIVATE;

constexpr const char *kPortNames[VmuViews::kPortCount] = {
	"VMU A1",
	"VMU B1",
	"VMU C1",
	"VMU D1",
};

constexpr unsigned kPortAnchors[VmuViews::kPortCount] = {
	RETRO_VIDEO_SCREEN_ANCHOR_TOP_LEFT,
	RETRO_VIDEO_SCREEN_ANCHOR_TOP_RIGHT,
	RETRO_VIDEO_SCREEN_ANCHOR_BOTTOM_LEFT,
	RETRO_VIDEO_SCREEN_ANCHOR_BOTTOM_RIGHT,
};

constexpr size_t kMinPitch = VmuViews::kWidth * sizeof(uint32_t);

uint32_t packXrgb8888(uint8_t r, uint8_t g, uint8_t b)
{
	return 0xFF000000u
		| (static_cast<uint32_t>(r) << 16)
		| (static_cast<uint32_t>(g) << 8)
		| static_cast<uint32_t>(b);
}

void renderMonoTopDown(void *dstData, size_t dstPitch, const uint8_t *monoPixels,
                       uint32_t onPixel, uint32_t offPixel)
{
	auto *dstBytes = static_cast<uint8_t *>(dstData);
	for (unsigned y = 0; y < VmuViews::kHeight; y++)
	{
		const uint8_t *srcRow = monoPixels + (VmuViews::kHeight - 1u - y) * VmuViews::kWidth;
		uint8_t *dstRow = dstBytes + y * dstPitch;
		for (unsigned x = 0; x < VmuViews::kWidth; x++)
		{
			const uint32_t px = srcRow[x] != 0 ? onPixel : offPixel;
			std::memcpy(dstRow + x * sizeof(uint32_t), &px, sizeof(px));
		}
	}
}

} // namespace

void VmuViews::reset()
{
	active = false;
	mapActive = false;
	for (unsigned p = 0; p < kPortCount; p++)
	{
		PortState &st = portState[p];
		st.frontendHasImage = false;
		st.lastSerial = 0;
		std::memset(st.lastMono, 0, sizeof(st.lastMono));
		st.lastOnPixel = 0;
		st.lastOffPixel = 0;
		st.openLend = {};
	}
}

bool VmuViews::updateStatus(retro_environment_t environ_cb, bool isConsole)
{
	bool newActive = false;
	if (isConsole && environ_cb != nullptr)
	{
		unsigned status = 0;
		if (environ_cb(RETRO_ENVIRONMENT_GET_VIDEO_VIEWS_STATUS, &status))
			newActive = (status & kRequiredStatusFlags) == kRequiredStatusFlags;
	}
	const bool changed = (newActive != active);
	active = newActive;
	return changed;
}

void VmuViews::submitMap(retro_environment_t environ_cb,
                         int fbWidth, int fbHeight, float fbAspectRatio,
                         const VmuPortInput ports[kPortCount])
{
	if (environ_cb == nullptr)
		return;

	if (!active)
	{
		if (mapActive)
		{
			retro_video_views clearMap = {};
			environ_cb(RETRO_ENVIRONMENT_SET_VIDEO_VIEWS, &clearMap);
			mapActive = false;
			for (unsigned p = 0; p < kPortCount; p++)
				portState[p].frontendHasImage = false;
		}
		return;
	}

	if (fbWidth <= 0 || fbHeight <= 0 || ports == nullptr)
		return;

	retro_video_view view = {};
	view.x = 0;
	view.y = 0;
	view.width = static_cast<unsigned>(fbWidth);
	view.height = static_cast<unsigned>(fbHeight);
	view.screen = 0;
	view.eye = RETRO_VIDEO_VIEW_EYE_NONE;
	view.aspect_ratio = fbAspectRatio;

	retro_video_screen screens[kPortCount + 1] = {};
	screens[0].name = "Game";

	retro_video_screen_image images[kPortCount] = {};
	bool portIsActive[kPortCount] = {};
	bool needsUpload[kPortCount] = {};
	bool usedLend[kPortCount] = {};
	unsigned candidateSerial[kPortCount] = {};
	uint32_t onPixels[kPortCount] = {};
	uint32_t offPixels[kPortCount] = {};

	for (unsigned p = 0; p < kPortCount; p++)
	{
		retro_video_screen &screen = screens[p + 1];
		screen.name = kPortNames[p];
		screen.flags = kVmuScreenFlags;
		screen.show = RETRO_VIDEO_SCREEN_SHOW_HIDDEN;
		screen.base = 0;
		screen.size = 0.25f;
		screen.anchor = kPortAnchors[p];
		screen.opacity = 0.0f;
		screen.owners = 1u << p;

		const VmuPortInput &in = ports[p];
		const bool isPortActive = in.slot1HasVmu && in.written && in.monoPixels != nullptr;
		portIsActive[p] = isPortActive;

		if (!isPortActive)
		{
			screen.state = RETRO_VIDEO_SCREEN_STATE_ABSENT;
			screen.image = nullptr;
			continue;
		}

		screen.state = RETRO_VIDEO_SCREEN_STATE_ACTIVE;
		const uint32_t onPixel = packXrgb8888(in.onR, in.onG, in.onB);
		const uint32_t offPixel = packXrgb8888(in.offR, in.offG, in.offB);
		onPixels[p] = onPixel;
		offPixels[p] = offPixel;

		PortState &st = portState[p];
		needsUpload[p] = !st.frontendHasImage
			|| onPixel != st.lastOnPixel
			|| offPixel != st.lastOffPixel
			|| std::memcmp(in.monoPixels, st.lastMono, kWidth * kHeight) != 0;

		retro_video_screen_image &img = images[p];
		img.width = kWidth;
		img.height = kHeight;
		img.format = RETRO_PIXEL_FORMAT_XRGB8888;
		img.aspect_ratio = 0.0f;

		if (!needsUpload[p])
		{
			img.data = nullptr;
			img.pitch = kMinPitch;
			img.serial = st.lastSerial;
		}
		else
		{
			void *dstData = nullptr;
			size_t dstPitch = 0;

			if (st.openLend.data != nullptr)
			{
				dstData = st.openLend.data;
				dstPitch = st.openLend.pitch;
				usedLend[p] = true;
			}
			else
			{
				retro_video_screen_buffer buf = {};
				buf.screen = p + 1;
				buf.width = kWidth;
				buf.height = kHeight;
				buf.format = RETRO_PIXEL_FORMAT_XRGB8888;
				if (environ_cb(RETRO_ENVIRONMENT_GET_VIDEO_SCREEN_BUFFER, &buf)
					&& buf.data != nullptr
					&& buf.pitch >= kMinPitch)
				{
					st.openLend.data = buf.data;
					st.openLend.pitch = buf.pitch;
					dstData = buf.data;
					dstPitch = buf.pitch;
					usedLend[p] = true;
				}
				else
				{
					dstData = st.fallbackBuf;
					dstPitch = kMinPitch;
					usedLend[p] = false;
				}
			}

			renderMonoTopDown(dstData, dstPitch, in.monoPixels, onPixel, offPixel);
			candidateSerial[p] = nextSerial(st.lastSerial);
			img.data = dstData;
			img.pitch = dstPitch;
			img.serial = candidateSerial[p];
		}

		screen.image = &img;
	}

	unsigned leftOut = 0;
	retro_video_views map = {};
	map.views = &view;
	map.num_views = 1;
	map.flags = RETRO_VIDEO_VIEWS_FLAG_SCREENS;
	map.num_screens = kPortCount + 1;
	map.screens = screens;
	map.screens_left_out = &leftOut;

	if (!environ_cb(RETRO_ENVIRONMENT_SET_VIDEO_VIEWS, &map))
		return;

	mapActive = true;
	for (unsigned p = 0; p < kPortCount; p++)
	{
		if ((leftOut & (1u << (p + 1))) != 0)
			continue;

		PortState &st = portState[p];
		if (portIsActive[p])
		{
			if (needsUpload[p])
			{
				std::memcpy(st.lastMono, ports[p].monoPixels, kWidth * kHeight);
				st.lastOnPixel = onPixels[p];
				st.lastOffPixel = offPixels[p];
				st.lastSerial = candidateSerial[p];
				st.frontendHasImage = true;
				if (usedLend[p])
					st.openLend = {};
			}
		}
		else
		{
			st.frontendHasImage = false;
		}
	}
}
