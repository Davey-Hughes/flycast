#include "gtest/gtest.h"
#include "rend/osd.h"
#include "vmu_views.h"

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

TEST(OsdVmuMonoTest, UnwrittenReturnsFalse)
{
	blankVmus();

	u8 dst[48 * 32];
	std::memset(dst, 0xA5, sizeof(dst));
	u64 gen = 0;

	EXPECT_FALSE(getVmuMonoScreen(0, dst, gen));
	EXPECT_FALSE(getVmuMonoScreen(-1, dst, gen));
	EXPECT_FALSE(getVmuMonoScreen(8, dst, gen));
	EXPECT_EQ(gen, 0u);
	for (u8 b : dst)
		EXPECT_EQ(b, 0xA5);
}

TEST(OsdVmuMonoTest, PushCapturesRawMonoAndMonotonicGeneration)
{
	blankVmus();

	u8 pat1[48 * 32];
	u8 pat2[48 * 32];
	for (size_t i = 0; i < sizeof(pat1); i++)
	{
		pat1[i] = (i % 2 == 0) ? 1 : 0;
		pat2[i] = (i % 3 == 0) ? 0xFF : 0;
	}

	u8 dst[48 * 32];
	std::memset(dst, 0xCC, sizeof(dst));

	push_vmu_screen(0, 0, pat1);
	u64 gen1 = 0;
	ASSERT_TRUE(getVmuMonoScreen(0, dst, gen1));
	EXPECT_GT(gen1, 0u);
	EXPECT_EQ(std::memcmp(dst, pat1, sizeof(dst)), 0);

	push_vmu_screen(0, 0, pat2);
	u64 gen2 = gen1;
	ASSERT_TRUE(getVmuMonoScreen(0, dst, gen2));
	EXPECT_GT(gen2, gen1);
	EXPECT_EQ(std::memcmp(dst, pat2, sizeof(dst)), 0);

	u8 sentinel[48 * 32];
	std::memset(sentinel, 0x5A, sizeof(sentinel));
	std::memcpy(dst, sentinel, sizeof(dst));
	u64 gen3 = gen2;
	ASSERT_TRUE(getVmuMonoScreen(0, dst, gen3));
	EXPECT_EQ(gen3, gen2);
	EXPECT_EQ(std::memcmp(dst, sentinel, sizeof(dst)), 0);
}

TEST(OsdVmuMonoTest, ClearVmuWrittenAndBlankVmusResetStateKeepGenerationMonotonic)
{
	blankVmus();

	u8 pat[48 * 32];
	std::memset(pat, 1, sizeof(pat));
	u8 dst[48 * 32];

	push_vmu_screen(0, 0, pat);
	u64 gen1 = 0;
	ASSERT_TRUE(getVmuMonoScreen(0, dst, gen1));

	clearVmuWritten();
	u64 genAfterClear = gen1;
	EXPECT_FALSE(getVmuMonoScreen(0, dst, genAfterClear));
	EXPECT_EQ(genAfterClear, gen1);

	push_vmu_screen(0, 0, pat);
	u64 gen2 = gen1;
	ASSERT_TRUE(getVmuMonoScreen(0, dst, gen2));
	EXPECT_GE(gen2, gen1 + 2);

	push_vmu_screen(1, 0, pat);
	clearVmuWritten(-1);
	clearVmuWritten(8);
	clearVmuWritten(0);
	EXPECT_FALSE(getVmuMonoScreen(0, dst, genAfterClear));
	u64 genPort1 = 0;
	EXPECT_TRUE(getVmuMonoScreen(2, dst, genPort1));

	push_vmu_screen(0, 0, pat);
	u64 gen2b = gen2;
	ASSERT_TRUE(getVmuMonoScreen(0, dst, gen2b));
	EXPECT_GE(gen2b, gen2 + 2);

	blankVmus();
	u64 genAfterBlank = gen2b;
	EXPECT_FALSE(getVmuMonoScreen(0, dst, genAfterBlank));
	EXPECT_FALSE(getVmuMonoScreen(2, dst, genAfterBlank));
	EXPECT_EQ(genAfterBlank, gen2b);

	push_vmu_screen(0, 0, pat);
	u64 gen3 = gen2b;
	ASSERT_TRUE(getVmuMonoScreen(0, dst, gen3));
	EXPECT_GE(gen3, gen2b + 2);
}

struct VmuViewsTestAccess
{
	static void setLastSerial(VmuViews &views, unsigned port, unsigned serial)
	{
		views.portState[port].lastSerial = serial;
	}
};

namespace
{

struct RecordedBufferRequest
{
	unsigned screen = 0;
	unsigned width = 0;
	unsigned height = 0;
	unsigned format = 0;
	bool accepted = false;
	void *returnedData = nullptr;
	size_t returnedPitch = 0;
};

struct RecordedImage
{
	bool present = false;
	const void *data = nullptr;
	unsigned width = 0;
	unsigned height = 0;
	size_t pitch = 0;
	unsigned format = 0;
	float aspect_ratio = 0.0f;
	unsigned serial = 0;
	std::vector<uint8_t> pixels;
};

struct RecordedScreen
{
	std::string name;
	bool nameIsNull = true;
	unsigned flags = 0;
	unsigned state = 0;
	unsigned show = 0;
	unsigned base = 0;
	float size = 0.0f;
	unsigned anchor = 0;
	float opacity = 0.0f;
	unsigned order = 0;
	unsigned owners = 0;
	unsigned swap_with = 0;
	unsigned group = 0;
	RecordedImage image;
};

struct RecordedViewsMap
{
	bool viewsIsNull = true;
	unsigned num_views = 0;
	unsigned flags = 0;
	unsigned num_screens = 0;
	std::vector<retro_video_view> views;
	std::vector<RecordedScreen> screens;
	bool accepted = false;
	unsigned screens_left_out = 0;
};

class MockViewsEnv
{
public:
	bool statusSupported = true;
	unsigned statusFlags = 0;
	unsigned statusCalls = 0;

	bool lendAccepted = true;
	size_t lendPitch = VmuViews::kWidth * sizeof(uint32_t);
	bool lendReturnsNullData = false;
	uint8_t lendFillByte = 0xCC;

	bool setViewsAccepted = true;
	unsigned screensLeftOut = 0;

	std::vector<std::unique_ptr<std::vector<uint8_t>>> lentBuffers;
	std::vector<RecordedBufferRequest> bufferRequests;
	std::vector<RecordedViewsMap> maps;

	MockViewsEnv() { current = this; }
	~MockViewsEnv() { current = nullptr; }

	static bool callback(unsigned cmd, void *data)
	{
		if (current == nullptr)
			return false;
		return current->handle(cmd, data);
	}

	unsigned lendCallsForScreen(unsigned screen) const
	{
		unsigned count = 0;
		for (const auto &req : bufferRequests)
			if (req.screen == screen)
				count++;
		return count;
	}

private:
	static MockViewsEnv *current;

	bool handle(unsigned cmd, void *data)
	{
		if (cmd == RETRO_ENVIRONMENT_GET_VIDEO_VIEWS_STATUS)
		{
			statusCalls++;
			if (!statusSupported || data == nullptr)
				return false;
			*static_cast<unsigned *>(data) = statusFlags;
			return true;
		}
		if (cmd == RETRO_ENVIRONMENT_GET_VIDEO_SCREEN_BUFFER)
		{
			auto *buf = static_cast<retro_video_screen_buffer *>(data);
			RecordedBufferRequest req;
			req.screen = buf->screen;
			req.width = buf->width;
			req.height = buf->height;
			req.format = buf->format;
			if (!lendAccepted)
			{
				req.accepted = false;
				bufferRequests.push_back(req);
				return false;
			}
			if (lendReturnsNullData)
			{
				buf->data = nullptr;
				buf->pitch = lendPitch;
			}
			else
			{
				const size_t bytes = std::max<size_t>(lendPitch, 1) * std::max<unsigned>(buf->height, 1);
				auto storage = std::make_unique<std::vector<uint8_t>>(bytes, lendFillByte);
				buf->data = storage->data();
				buf->pitch = lendPitch;
				lentBuffers.push_back(std::move(storage));
			}
			req.accepted = true;
			req.returnedData = buf->data;
			req.returnedPitch = buf->pitch;
			bufferRequests.push_back(req);
			return true;
		}
		if (cmd == RETRO_ENVIRONMENT_SET_VIDEO_VIEWS)
		{
			const auto *m = static_cast<const retro_video_views *>(data);
			RecordedViewsMap rec;
			rec.viewsIsNull = (m->views == nullptr);
			rec.num_views = m->num_views;
			rec.flags = m->flags;
			rec.num_screens = m->num_screens;
			if (m->views != nullptr)
				rec.views.assign(m->views, m->views + m->num_views);
			if ((m->flags & RETRO_VIDEO_VIEWS_FLAG_SCREENS) != 0 && m->screens != nullptr)
			{
				rec.screens.resize(m->num_screens);
				for (unsigned i = 0; i < m->num_screens; i++)
				{
					const retro_video_screen &src = m->screens[i];
					RecordedScreen &dst = rec.screens[i];
					dst.nameIsNull = (src.name == nullptr);
					if (src.name != nullptr)
						dst.name = src.name;
					dst.flags = src.flags;
					dst.state = src.state;
					dst.show = src.show;
					dst.base = src.base;
					dst.size = src.size;
					dst.anchor = src.anchor;
					dst.opacity = src.opacity;
					dst.order = src.order;
					dst.owners = src.owners;
					dst.swap_with = src.swap_with;
					dst.group = src.group;
					if (src.image != nullptr)
					{
						dst.image.present = true;
						dst.image.data = src.image->data;
						dst.image.width = src.image->width;
						dst.image.height = src.image->height;
						dst.image.pitch = src.image->pitch;
						dst.image.format = src.image->format;
						dst.image.aspect_ratio = src.image->aspect_ratio;
						dst.image.serial = src.image->serial;
						if (src.image->data != nullptr && src.image->height > 0 && src.image->pitch > 0)
						{
							const auto *bytes = static_cast<const uint8_t *>(src.image->data);
							dst.image.pixels.assign(bytes, bytes + src.image->height * src.image->pitch);
						}
					}
				}
			}
			rec.accepted = setViewsAccepted;
			if (setViewsAccepted)
			{
				if (m->screens_left_out != nullptr)
					*m->screens_left_out = screensLeftOut;
				rec.screens_left_out = screensLeftOut;
			}
			maps.push_back(std::move(rec));
			return setViewsAccepted;
		}
		return false;
	}
};

MockViewsEnv *MockViewsEnv::current = nullptr;

uint32_t readXrgbPixel(const std::vector<uint8_t> &buf, size_t pitch, unsigned x, unsigned y)
{
	uint32_t px = 0;
	std::memcpy(&px, buf.data() + y * pitch + x * sizeof(uint32_t), sizeof(px));
	return px;
}

VmuPortInput makePort(const uint8_t *mono,
                      uint8_t onR = 50, uint8_t onG = 54, uint8_t onB = 93,
                      uint8_t offR = 135, uint8_t offG = 161, uint8_t offB = 134)
{
	VmuPortInput port;
	port.slot1HasVmu = true;
	port.written = true;
	port.monoPixels = mono;
	port.onR = onR;
	port.onG = onG;
	port.onB = onB;
	port.offR = offR;
	port.offG = offG;
	port.offB = offB;
	return port;
}

constexpr unsigned kActiveFlags =
	RETRO_VIDEO_VIEWS_STATUS_PRESENTS |
	RETRO_VIDEO_VIEWS_STATUS_SCREENS |
	RETRO_VIDEO_VIEWS_STATUS_IMAGES;

} // namespace

TEST(VmuViewsTest, InactiveWithoutScreensOrImagesOrConsole)
{
	MockViewsEnv env;
	VmuViews views;
	VmuPortInput ports[VmuViews::kPortCount] = {};

	env.statusFlags = 0;
	EXPECT_FALSE(views.updateStatus(MockViewsEnv::callback, true));
	EXPECT_FALSE(views.isActive());
	views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);

	env.statusFlags = RETRO_VIDEO_VIEWS_STATUS_PRESENTS;
	EXPECT_FALSE(views.updateStatus(MockViewsEnv::callback, true));
	EXPECT_FALSE(views.isActive());
	views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);

	env.statusFlags = RETRO_VIDEO_VIEWS_STATUS_PRESENTS | RETRO_VIDEO_VIEWS_STATUS_SCREENS;
	EXPECT_FALSE(views.updateStatus(MockViewsEnv::callback, true));
	EXPECT_FALSE(views.isActive());
	views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);

	env.statusFlags = RETRO_VIDEO_VIEWS_STATUS_SCREENS | RETRO_VIDEO_VIEWS_STATUS_IMAGES;
	EXPECT_FALSE(views.updateStatus(MockViewsEnv::callback, true));
	EXPECT_FALSE(views.isActive());
	views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);

	env.statusFlags = kActiveFlags;
	EXPECT_FALSE(views.updateStatus(MockViewsEnv::callback, false));
	EXPECT_FALSE(views.isActive());
	views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);

	EXPECT_TRUE(env.maps.empty());
	EXPECT_TRUE(env.bufferRequests.empty());
}

TEST(VmuViewsTest, ActiveAllAbsentMapContract)
{
	MockViewsEnv env;
	env.statusFlags = kActiveFlags;

	VmuViews views;
	ASSERT_TRUE(views.updateStatus(MockViewsEnv::callback, true));
	ASSERT_TRUE(views.isActive());

	VmuPortInput ports[VmuViews::kPortCount] = {};
	views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);

	ASSERT_EQ(env.maps.size(), 1u);
	EXPECT_TRUE(env.bufferRequests.empty());

	const RecordedViewsMap &m = env.maps.back();
	ASSERT_EQ(m.num_views, 1u);
	ASSERT_EQ(m.views.size(), 1u);
	EXPECT_EQ(m.views[0].x, 0u);
	EXPECT_EQ(m.views[0].y, 0u);
	EXPECT_EQ(m.views[0].width, 640u);
	EXPECT_EQ(m.views[0].height, 480u);
	EXPECT_EQ(m.views[0].screen, 0u);
	EXPECT_EQ(m.views[0].eye, RETRO_VIDEO_VIEW_EYE_NONE);
	EXPECT_FLOAT_EQ(m.views[0].aspect_ratio, 4.0f / 3.0f);

	EXPECT_EQ(m.flags, RETRO_VIDEO_VIEWS_FLAG_SCREENS);
	ASSERT_EQ(m.num_screens, 5u);
	ASSERT_EQ(m.screens.size(), 5u);

	EXPECT_FALSE(m.screens[0].nameIsNull);
	EXPECT_EQ(m.screens[0].name, "Game");
	EXPECT_FALSE(m.screens[0].image.present);

	const char *expectedNames[4] = { "VMU A1", "VMU B1", "VMU C1", "VMU D1" };
	const unsigned expectedAnchors[4] = {
		RETRO_VIDEO_SCREEN_ANCHOR_TOP_LEFT,
		RETRO_VIDEO_SCREEN_ANCHOR_TOP_RIGHT,
		RETRO_VIDEO_SCREEN_ANCHOR_BOTTOM_LEFT,
		RETRO_VIDEO_SCREEN_ANCHOR_BOTTOM_RIGHT,
	};
	const unsigned expectedFlags =
		RETRO_VIDEO_SCREEN_FLAG_NO_INPUT |
		RETRO_VIDEO_SCREEN_FLAG_SHARP |
		RETRO_VIDEO_SCREEN_FLAG_NO_SHADER |
		RETRO_VIDEO_SCREEN_FLAG_PRIVATE;

	for (unsigned p = 0; p < VmuViews::kPortCount; p++)
	{
		const RecordedScreen &s = m.screens[p + 1];
		EXPECT_FALSE(s.nameIsNull);
		EXPECT_EQ(s.name, expectedNames[p]);
		EXPECT_EQ(s.flags, expectedFlags);
		EXPECT_EQ(s.state, RETRO_VIDEO_SCREEN_STATE_ABSENT);
		EXPECT_EQ(s.show, RETRO_VIDEO_SCREEN_SHOW_HIDDEN);
		EXPECT_EQ(s.base, 0u);
		EXPECT_FLOAT_EQ(s.size, 0.25f);
		EXPECT_EQ(s.anchor, expectedAnchors[p]);
		EXPECT_FLOAT_EQ(s.opacity, 0.0f);
		EXPECT_EQ(s.owners, 1u << p);
		EXPECT_FALSE(s.image.present);
	}
}

TEST(VmuViewsTest, FirstWriteLendsFlipsRowsAndAppliesPolarityWithPaddedPitch)
{
	MockViewsEnv env;
	env.statusFlags = kActiveFlags;
	env.lendPitch = 256;

	VmuViews views;
	ASSERT_TRUE(views.updateStatus(MockViewsEnv::callback, true));

	uint8_t mono[VmuViews::kWidth * VmuViews::kHeight];
	std::memset(mono, 0x00, sizeof(mono));
	mono[0 * VmuViews::kWidth + 0] = 0xFF;     // bottom-left -> output row 31, col 0
	mono[31 * VmuViews::kWidth + 46] = 0x01;   // top row -> output row 0, col 46
	mono[31 * VmuViews::kWidth + 47] = 0x00;   // top-right -> output row 0, col 47

	VmuPortInput ports[VmuViews::kPortCount] = {};
	ports[0] = makePort(mono, 0x12, 0x34, 0x56, 0x9A, 0xBC, 0xDE);

	views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);

	ASSERT_EQ(env.bufferRequests.size(), 1u);
	EXPECT_EQ(env.bufferRequests[0].screen, 1u);
	EXPECT_EQ(env.bufferRequests[0].width, 48u);
	EXPECT_EQ(env.bufferRequests[0].height, 32u);
	EXPECT_EQ(env.bufferRequests[0].format, RETRO_PIXEL_FORMAT_XRGB8888);

	ASSERT_EQ(env.maps.size(), 1u);
	const RecordedScreen &s1 = env.maps.back().screens[1];
	EXPECT_EQ(s1.state, RETRO_VIDEO_SCREEN_STATE_ACTIVE);
	ASSERT_TRUE(s1.image.present);
	EXPECT_EQ(s1.image.data, env.bufferRequests[0].returnedData);
	EXPECT_EQ(s1.image.width, 48u);
	EXPECT_EQ(s1.image.height, 32u);
	EXPECT_EQ(s1.image.pitch, 256u);
	EXPECT_EQ(s1.image.format, RETRO_PIXEL_FORMAT_XRGB8888);
	EXPECT_FLOAT_EQ(s1.image.aspect_ratio, 0.0f);
	EXPECT_EQ(s1.image.serial, 1u);

	const uint32_t expectedOn = 0xFF123456u;
	const uint32_t expectedOff = 0xFF9ABCDEu;
	EXPECT_EQ(readXrgbPixel(s1.image.pixels, 256, 46, 0), expectedOn);
	EXPECT_EQ(readXrgbPixel(s1.image.pixels, 256, 47, 0), expectedOff);
	EXPECT_EQ(readXrgbPixel(s1.image.pixels, 256, 0, 31), expectedOn);
	for (unsigned y = 0; y < VmuViews::kHeight; y++)
	{
		for (size_t b = VmuViews::kWidth * 4; b < 256; b++)
			EXPECT_EQ(s1.image.pixels[y * 256 + b], env.lendFillByte);
	}

	env.lendPitch = 194;
	ports[1] = makePort(mono, 0x12, 0x34, 0x56, 0x9A, 0xBC, 0xDE);
	views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);
	const RecordedScreen &s2 = env.maps.back().screens[2];
	ASSERT_TRUE(s2.image.present);
	EXPECT_EQ(s2.image.pitch, 194u);
	EXPECT_EQ(readXrgbPixel(s2.image.pixels, 194, 46, 0), expectedOn);
	EXPECT_EQ(readXrgbPixel(s2.image.pixels, 194, 47, 0), expectedOff);
	EXPECT_EQ(readXrgbPixel(s2.image.pixels, 194, 0, 31), expectedOn);
	for (unsigned y = 0; y < VmuViews::kHeight; y++)
	{
		EXPECT_EQ(s2.image.pixels[y * 194 + VmuViews::kWidth * 4], env.lendFillByte);
		EXPECT_EQ(s2.image.pixels[y * 194 + VmuViews::kWidth * 4 + 1], env.lendFillByte);
	}
}

TEST(VmuViewsTest, UnchangedFrameSendsNullDataWithoutLend)
{
	MockViewsEnv env;
	env.statusFlags = kActiveFlags;

	VmuViews views;
	ASSERT_TRUE(views.updateStatus(MockViewsEnv::callback, true));

	uint8_t mono1[VmuViews::kWidth * VmuViews::kHeight];
	for (size_t i = 0; i < sizeof(mono1); i++)
		mono1[i] = (i % 5 == 0) ? 0xFF : 0x00;
	uint8_t mono2[VmuViews::kWidth * VmuViews::kHeight];
	std::memcpy(mono2, mono1, sizeof(mono1));

	VmuPortInput ports[VmuViews::kPortCount] = {};
	ports[0] = makePort(mono1);
	views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);
	ASSERT_EQ(env.bufferRequests.size(), 1u);
	ASSERT_EQ(env.maps.back().screens[1].image.serial, 1u);

	ports[0] = makePort(mono2);
	views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);

	EXPECT_EQ(env.bufferRequests.size(), 1u);
	ASSERT_EQ(env.maps.size(), 2u);
	const RecordedScreen &s1 = env.maps.back().screens[1];
	EXPECT_EQ(s1.state, RETRO_VIDEO_SCREEN_STATE_ACTIVE);
	ASSERT_TRUE(s1.image.present);
	EXPECT_EQ(s1.image.data, nullptr);
	EXPECT_EQ(s1.image.serial, 1u);
	EXPECT_EQ(s1.image.width, 48u);
	EXPECT_EQ(s1.image.height, 32u);
	EXPECT_EQ(s1.image.pitch, 48u * 4u);
	EXPECT_EQ(s1.image.format, RETRO_PIXEL_FORMAT_XRGB8888);
	EXPECT_FLOAT_EQ(s1.image.aspect_ratio, 0.0f);
}

TEST(VmuViewsTest, ColorOptionChangeReuploadsImmediately)
{
	MockViewsEnv env;
	env.statusFlags = kActiveFlags;

	VmuViews views;
	ASSERT_TRUE(views.updateStatus(MockViewsEnv::callback, true));

	uint8_t mono[VmuViews::kWidth * VmuViews::kHeight];
	std::memset(mono, 0x00, sizeof(mono));
	mono[31 * VmuViews::kWidth + 0] = 0xFF; // top-left -> output row 0, col 0

	VmuPortInput ports[VmuViews::kPortCount] = {};
	ports[0] = makePort(mono, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60);
	views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);
	ASSERT_EQ(env.bufferRequests.size(), 1u);
	ASSERT_EQ(env.maps.back().screens[1].image.serial, 1u);

	ports[0] = makePort(mono, 0xAA, 0xBB, 0xCC, 0x40, 0x50, 0x60);
	views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);

	EXPECT_EQ(env.bufferRequests.size(), 2u);
	const RecordedImage &img2 = env.maps.back().screens[1].image;
	ASSERT_TRUE(img2.present);
	EXPECT_NE(img2.data, nullptr);
	EXPECT_EQ(img2.serial, 2u);
	EXPECT_EQ(readXrgbPixel(img2.pixels, img2.pitch, 0, 0), 0xFFAABBCCu);
	EXPECT_EQ(readXrgbPixel(img2.pixels, img2.pitch, 1, 0), 0xFF405060u);

	ports[0] = makePort(mono, 0xAA, 0xBB, 0xCC, 0x11, 0x22, 0x33);
	views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);

	EXPECT_EQ(env.bufferRequests.size(), 3u);
	const RecordedImage &img3 = env.maps.back().screens[1].image;
	ASSERT_TRUE(img3.present);
	EXPECT_NE(img3.data, nullptr);
	EXPECT_EQ(img3.serial, 3u);
	EXPECT_EQ(readXrgbPixel(img3.pixels, img3.pitch, 0, 0), 0xFFAABBCCu);
	EXPECT_EQ(readXrgbPixel(img3.pixels, img3.pitch, 1, 0), 0xFF112233u);
}

TEST(VmuViewsTest, CopyFallbackOnLendRefusalAndInvalidPitch)
{
	MockViewsEnv env;
	env.statusFlags = kActiveFlags;

	VmuViews views;
	ASSERT_TRUE(views.updateStatus(MockViewsEnv::callback, true));

	uint8_t mono[VmuViews::kWidth * VmuViews::kHeight];
	std::memset(mono, 0x00, sizeof(mono));
	mono[31 * VmuViews::kWidth + 0] = 0xFF;

	VmuPortInput ports[VmuViews::kPortCount] = {};
	ports[0] = makePort(mono, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66);

	env.lendAccepted = false;
	views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);
	ASSERT_EQ(env.bufferRequests.size(), 1u);
	{
		const RecordedImage &img = env.maps.back().screens[1].image;
		ASSERT_TRUE(img.present);
		EXPECT_NE(img.data, nullptr);
		EXPECT_EQ(img.pitch, 48u * 4u);
		EXPECT_EQ(img.serial, 1u);
		EXPECT_EQ(readXrgbPixel(img.pixels, img.pitch, 0, 0), 0xFF112233u);
		EXPECT_EQ(readXrgbPixel(img.pixels, img.pitch, 1, 0), 0xFF445566u);
	}

	mono[31 * VmuViews::kWidth + 1] = 0xFF;
	env.lendAccepted = true;
	env.lendReturnsNullData = false;
	env.lendPitch = 64;
	views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);
	ASSERT_EQ(env.bufferRequests.size(), 2u);
	{
		const RecordedImage &img = env.maps.back().screens[1].image;
		ASSERT_TRUE(img.present);
		EXPECT_NE(img.data, nullptr);
		EXPECT_NE(img.data, env.bufferRequests[1].returnedData);
		EXPECT_EQ(img.pitch, 48u * 4u);
		EXPECT_EQ(img.serial, 2u);
		EXPECT_EQ(readXrgbPixel(img.pixels, img.pitch, 1, 0), 0xFF112233u);
		const auto &badBuf = *env.lentBuffers.back();
		for (uint8_t b : badBuf)
			EXPECT_EQ(b, env.lendFillByte);
	}

	mono[31 * VmuViews::kWidth + 2] = 0xFF;
	env.lendAccepted = true;
	env.lendReturnsNullData = true;
	env.lendPitch = 256;
	views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);
	ASSERT_EQ(env.bufferRequests.size(), 3u);
	{
		const RecordedImage &img = env.maps.back().screens[1].image;
		ASSERT_TRUE(img.present);
		EXPECT_NE(img.data, nullptr);
		EXPECT_EQ(img.pitch, 48u * 4u);
		EXPECT_EQ(img.serial, 3u);
		EXPECT_EQ(readXrgbPixel(img.pixels, img.pitch, 2, 0), 0xFF112233u);
	}

	mono[31 * VmuViews::kWidth + 3] = 0xFF;
	env.lendReturnsNullData = false;
	env.lendPitch = 48 * 4;
	views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);
	ASSERT_EQ(env.bufferRequests.size(), 4u);
	EXPECT_EQ(env.maps.back().screens[1].image.data, env.bufferRequests[3].returnedData);
	EXPECT_EQ(env.maps.back().screens[1].image.serial, 4u);
}

TEST(VmuViewsTest, RefusedMapAndLeftOutKeepAndReuseOpenLend)
{
	{
		MockViewsEnv env;
		env.statusFlags = kActiveFlags;
		env.setViewsAccepted = false;

		VmuViews views;
		ASSERT_TRUE(views.updateStatus(MockViewsEnv::callback, true));

		uint8_t mono[VmuViews::kWidth * VmuViews::kHeight];
		std::memset(mono, 0x00, sizeof(mono));
		mono[0] = 0xFF;

		VmuPortInput ports[VmuViews::kPortCount] = {};
		ports[0] = makePort(mono);

		views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);
		ASSERT_EQ(env.bufferRequests.size(), 1u);
		void *lentPtr = env.bufferRequests[0].returnedData;
		EXPECT_EQ(env.maps.back().screens[1].image.data, lentPtr);
		EXPECT_EQ(env.maps.back().screens[1].image.serial, 1u);

		env.setViewsAccepted = true;
		views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);
		EXPECT_EQ(env.bufferRequests.size(), 1u);
		EXPECT_EQ(env.maps.back().screens[1].image.data, lentPtr);
		EXPECT_EQ(env.maps.back().screens[1].image.serial, 1u);

		mono[1] = 0xFF;
		views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);
		EXPECT_EQ(env.bufferRequests.size(), 2u);
		EXPECT_EQ(env.maps.back().screens[1].image.data, env.bufferRequests[1].returnedData);
		EXPECT_EQ(env.maps.back().screens[1].image.serial, 2u);
	}

	{
		MockViewsEnv env;
		env.statusFlags = kActiveFlags;
		env.setViewsAccepted = true;
		env.screensLeftOut = (1u << 1);

		VmuViews views;
		ASSERT_TRUE(views.updateStatus(MockViewsEnv::callback, true));

		uint8_t mono[VmuViews::kWidth * VmuViews::kHeight];
		std::memset(mono, 0x00, sizeof(mono));
		mono[0] = 0xFF;

		VmuPortInput ports[VmuViews::kPortCount] = {};
		ports[0] = makePort(mono);

		views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);
		ASSERT_EQ(env.bufferRequests.size(), 1u);
		void *lentPtr = env.bufferRequests[0].returnedData;
		EXPECT_EQ(env.maps.back().screens[1].image.serial, 1u);

		env.screensLeftOut = 0;
		views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);
		EXPECT_EQ(env.bufferRequests.size(), 1u);
		EXPECT_EQ(env.maps.back().screens[1].image.data, lentPtr);
		EXPECT_EQ(env.maps.back().screens[1].image.serial, 1u);

		views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);
		EXPECT_EQ(env.bufferRequests.size(), 1u);
		EXPECT_EQ(env.maps.back().screens[1].image.data, nullptr);
		EXPECT_EQ(env.maps.back().screens[1].image.serial, 1u);
	}
}

TEST(VmuViewsTest, ActiveToAbsentDropsFrontendImageAndReuploadsOnReturn)
{
	MockViewsEnv env;
	env.statusFlags = kActiveFlags;

	VmuViews views;
	ASSERT_TRUE(views.updateStatus(MockViewsEnv::callback, true));

	uint8_t mono[VmuViews::kWidth * VmuViews::kHeight];
	std::memset(mono, 0x00, sizeof(mono));
	mono[10] = 0xFF;

	VmuPortInput ports[VmuViews::kPortCount] = {};
	ports[0] = makePort(mono);
	views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);
	ASSERT_EQ(env.maps.back().screens[1].state, RETRO_VIDEO_SCREEN_STATE_ACTIVE);
	ASSERT_EQ(env.maps.back().screens[1].image.serial, 1u);

	ports[0].slot1HasVmu = false;
	views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);
	EXPECT_EQ(env.maps.back().screens[1].state, RETRO_VIDEO_SCREEN_STATE_ABSENT);
	EXPECT_FALSE(env.maps.back().screens[1].image.present);

	ports[0].slot1HasVmu = true;
	views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);
	EXPECT_EQ(env.maps.back().screens[1].state, RETRO_VIDEO_SCREEN_STATE_ACTIVE);
	ASSERT_TRUE(env.maps.back().screens[1].image.present);
	EXPECT_NE(env.maps.back().screens[1].image.data, nullptr);
	EXPECT_EQ(env.maps.back().screens[1].image.serial, 2u);

	ports[0].written = false;
	views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);
	EXPECT_EQ(env.maps.back().screens[1].state, RETRO_VIDEO_SCREEN_STATE_ABSENT);
	EXPECT_FALSE(env.maps.back().screens[1].image.present);

	ports[0].written = true;
	views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);
	EXPECT_EQ(env.maps.back().screens[1].state, RETRO_VIDEO_SCREEN_STATE_ACTIVE);
	ASSERT_TRUE(env.maps.back().screens[1].image.present);
	EXPECT_NE(env.maps.back().screens[1].image.data, nullptr);
	EXPECT_EQ(env.maps.back().screens[1].image.serial, 3u);
}

TEST(VmuViewsTest, StatusLossClearsMapAndRecoveryReuploads)
{
	MockViewsEnv env;
	env.statusFlags = kActiveFlags;

	VmuViews views;
	ASSERT_TRUE(views.updateStatus(MockViewsEnv::callback, true));

	uint8_t mono0[VmuViews::kWidth * VmuViews::kHeight];
	uint8_t mono1[VmuViews::kWidth * VmuViews::kHeight];
	std::memset(mono0, 0x00, sizeof(mono0));
	std::memset(mono1, 0xFF, sizeof(mono1));
	mono0[0] = 0xFF;

	VmuPortInput ports[VmuViews::kPortCount] = {};
	ports[0] = makePort(mono0);
	ports[1] = makePort(mono1);

	// Screen 1 (port 0) accepted; screen 2 (port 1) left out so it holds an open lend across the status drop.
	env.screensLeftOut = (1u << 2);
	views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);
	ASSERT_EQ(env.maps.size(), 1u);
	ASSERT_EQ(env.lendCallsForScreen(1), 1u);
	ASSERT_EQ(env.lendCallsForScreen(2), 1u);
	void *port1LentPtr = nullptr;
	std::vector<uint8_t> *port1LentBuf = nullptr;
	for (size_t i = 0; i < env.bufferRequests.size(); i++)
	{
		if (env.bufferRequests[i].screen == 2u)
		{
			port1LentPtr = env.bufferRequests[i].returnedData;
			port1LentBuf = env.lentBuffers[i].get();
		}
	}
	ASSERT_NE(port1LentPtr, nullptr);
	ASSERT_NE(port1LentBuf, nullptr);
	std::fill(port1LentBuf->begin(), port1LentBuf->end(), static_cast<uint8_t>(0x5A));

	env.statusFlags = RETRO_VIDEO_VIEWS_STATUS_PRESENTS | RETRO_VIDEO_VIEWS_STATUS_SCREENS;
	EXPECT_TRUE(views.updateStatus(MockViewsEnv::callback, true));
	EXPECT_FALSE(views.isActive());

	views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);
	ASSERT_EQ(env.maps.size(), 2u);
	EXPECT_TRUE(env.maps.back().viewsIsNull);
	EXPECT_EQ(env.maps.back().num_views, 0u);
	EXPECT_EQ(env.maps.back().flags, 0u);

	views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);
	EXPECT_EQ(env.maps.size(), 2u);

	for (uint8_t b : *port1LentBuf)
		EXPECT_EQ(b, 0x5Au);

	env.statusFlags = kActiveFlags;
	env.screensLeftOut = 0;
	EXPECT_TRUE(views.updateStatus(MockViewsEnv::callback, true));
	EXPECT_TRUE(views.isActive());

	views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);
	ASSERT_EQ(env.maps.size(), 3u);

	const RecordedImage &img0 = env.maps.back().screens[1].image;
	ASSERT_TRUE(img0.present);
	EXPECT_NE(img0.data, nullptr);
	EXPECT_EQ(img0.serial, 2u);
	EXPECT_EQ(env.lendCallsForScreen(1), 2u);

	const RecordedImage &img1 = env.maps.back().screens[2].image;
	ASSERT_TRUE(img1.present);
	EXPECT_EQ(img1.data, port1LentPtr);
	EXPECT_EQ(img1.serial, 1u);
	EXPECT_EQ(env.lendCallsForScreen(2), 1u);
}

TEST(VmuViewsTest, ZeroFrameSizeSkippedAndResetDiscardsOpenLendsAndSerialSkipsZero)
{
	MockViewsEnv env;
	env.statusFlags = kActiveFlags;

	VmuViews views;
	ASSERT_TRUE(views.updateStatus(MockViewsEnv::callback, true));

	uint8_t mono[VmuViews::kWidth * VmuViews::kHeight];
	std::memset(mono, 0x00, sizeof(mono));
	mono[0] = 0xFF;

	VmuPortInput ports[VmuViews::kPortCount] = {};
	ports[0] = makePort(mono);

	views.submitMap(MockViewsEnv::callback, 0, 480, 4.0f / 3.0f, ports);
	views.submitMap(MockViewsEnv::callback, 640, 0, 4.0f / 3.0f, ports);
	views.submitMap(MockViewsEnv::callback, -1, 480, 4.0f / 3.0f, ports);
	EXPECT_TRUE(env.maps.empty());
	EXPECT_TRUE(env.bufferRequests.empty());

	VmuPortInput nullMonoPorts[VmuViews::kPortCount] = {};
	nullMonoPorts[0].slot1HasVmu = true;
	nullMonoPorts[0].written = true;
	nullMonoPorts[0].monoPixels = nullptr;
	views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, nullMonoPorts);
	ASSERT_EQ(env.maps.size(), 1u);
	EXPECT_EQ(env.maps.back().screens[1].state, RETRO_VIDEO_SCREEN_STATE_ABSENT);
	EXPECT_FALSE(env.maps.back().screens[1].image.present);
	EXPECT_TRUE(env.bufferRequests.empty());

	env.setViewsAccepted = false;
	views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);
	ASSERT_EQ(env.bufferRequests.size(), 1u);
	std::vector<uint8_t> *firstLentBuf = env.lentBuffers[0].get();
	std::fill(firstLentBuf->begin(), firstLentBuf->end(), static_cast<uint8_t>(0xA5));

	views.reset();
	EXPECT_FALSE(views.isActive());
	for (uint8_t b : *firstLentBuf)
		EXPECT_EQ(b, 0xA5u);

	env.setViewsAccepted = true;
	ASSERT_TRUE(views.updateStatus(MockViewsEnv::callback, true));
	views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);
	ASSERT_EQ(env.bufferRequests.size(), 2u);
	EXPECT_EQ(env.maps.back().screens[1].image.data, env.bufferRequests[1].returnedData);
	for (uint8_t b : *firstLentBuf)
		EXPECT_EQ(b, 0xA5u);

	EXPECT_EQ(VmuViews::nextSerial(UINT_MAX), 1u);
	VmuViewsTestAccess::setLastSerial(views, 0, UINT_MAX);
	mono[1] = 0xFF;
	views.submitMap(MockViewsEnv::callback, 640, 480, 4.0f / 3.0f, ports);
	EXPECT_EQ(env.maps.back().screens[1].image.serial, 1u);
}
