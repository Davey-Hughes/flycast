#include "gtest/gtest.h"
#include "rend/osd.h"

#include <cstring>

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
