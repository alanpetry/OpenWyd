#include "pch.h"
#include "Basedef.h"
#include "TMLog.h"

#include <cstdio>
#include <cstring>
#include <vector>

NewApp* g_pApp = nullptr;
ObjectManager* g_pObjectManager = nullptr;
RenderDevice* g_pDevice = nullptr;
char g_UIString[500][64]{};
int g_HeightWidth = 0;
int g_HeightHeight = 0;
int g_HeightPosX = 0;
int g_HeightPosY = 0;
char g_pAttribute[1024][1024]{};

#if defined(__EMSCRIPTEN__)
extern "C" int MessageBoxA(HWND, LPCSTR, LPCSTR, UINT)
{
	return 0;
}
#endif

void LOG_WRITELOG(const char*, ...)
{
}

namespace
{
	constexpr size_t kRecordCount = 248;
	constexpr size_t kRecordSize = 104;
	constexpr size_t kPayloadSize = kRecordCount * kRecordSize;
	constexpr size_t kTrailerSize = 4;
	constexpr size_t kFileSize = kPayloadSize + kTrailerSize;

	bool ReadAll(const char* path, std::vector<unsigned char>& output)
	{
		FILE* file = fopen(path, "rb");
		if (!file)
			return false;

		if (fseek(file, 0, SEEK_END) != 0)
		{
			fclose(file);
			return false;
		}

		const long length = ftell(file);
		if (length < 0 || fseek(file, 0, SEEK_SET) != 0)
		{
			fclose(file);
			return false;
		}

		output.resize(static_cast<size_t>(length));
		const size_t read = output.empty() ? 0 : fread(output.data(), 1, output.size(), file);
		const int error = ferror(file);
		fclose(file);
		return read == output.size() && !error;
	}

	bool WriteSkillData(const std::vector<unsigned char>& bytes)
	{
		FILE* file = fopen("SkillData.bin", "wb");
		if (!file)
			return false;

		const size_t written = bytes.empty() ? 0 : fwrite(bytes.data(), 1, bytes.size(), file);
		const int closeResult = fclose(file);
		return written == bytes.size() && closeResult == 0;
	}

	bool SpellTableIsZero()
	{
		const unsigned char* bytes = reinterpret_cast<const unsigned char*>(g_pSpell);
		for (size_t index = 0; index < sizeof(g_pSpell); ++index)
		{
			if (bytes[index] != 0)
				return false;
		}
		return true;
	}

	bool DecodedSpellTableIsOfficial()
	{
		if (g_pSpell[0].SkillPoint != 24 ||
			g_pSpell[0].TargetType != 3 ||
			g_pSpell[0].ManaSpent != 15 ||
			g_pSpell[0].Delay != 4 ||
			g_pSpell[0].Range != 2 ||
			g_pSpell[0].InstanceValue != 10 ||
			g_pSpell[0].SkillId != 1 ||
			g_pSpell[1].SkillId != 2 ||
			g_pSpell[102].SkillId != 103)
		{
			return false;
		}

		for (int index = 0; index < MAX_SPELL_LIST; ++index)
		{
			const bool shouldStartOnCooldown =
				index == 200 || index == 213 || index == 224;
			if ((g_pSpell[index].StartOnCooldown != 0) != shouldStartOnCooldown)
				return false;
		}

		return g_pSpell[200].SkillId == 201 &&
			g_pSpell[213].SkillId == 214 &&
			g_pSpell[224].SkillId == 225;
	}

	bool RunCase(
		const char* name,
		const std::vector<unsigned char>& bytes,
		bool expectedSuccess)
	{
		if (!WriteSkillData(bytes))
		{
			fprintf(stderr, "FAIL %s: could not write SkillData.bin\n", name);
			return false;
		}

		memset(g_pSpell, 0xCD, sizeof(g_pSpell));
		const bool succeeded = BASE_ReadSkillBin() != FALSE;
		if (succeeded != expectedSuccess)
		{
			fprintf(
				stderr,
				"FAIL %s: loader result=%d expected=%d\n",
				name,
				succeeded ? 1 : 0,
				expectedSuccess ? 1 : 0);
			return false;
		}

		const bool stateIsValid =
			expectedSuccess ? DecodedSpellTableIsOfficial() : SpellTableIsZero();
		if (!stateIsValid)
		{
			fprintf(stderr, "FAIL %s: unexpected g_pSpell state\n", name);
			return false;
		}

		printf("PASS %s\n", name);
		return true;
	}
}

int main(int argc, char** argv)
{
	if (argc != 2)
	{
		fprintf(stderr, "usage: skilldata_loader_harness <official-SkillData.bin>\n");
		return 2;
	}

	std::vector<unsigned char> officialBlob;
	if (!ReadAll(argv[1], officialBlob))
	{
		fprintf(stderr, "could not read official SkillData.bin: %s\n", argv[1]);
		return 2;
	}
	if (officialBlob.size() != kFileSize)
	{
		fprintf(
			stderr,
			"official SkillData.bin has %zu bytes; expected %zu\n",
			officialBlob.size(),
			kFileSize);
		return 2;
	}

	bool passed = true;
	passed = RunCase("official", officialBlob, true) && passed;

	std::vector<unsigned char> arbitraryTrailer = officialBlob;
	arbitraryTrailer[kPayloadSize + 0] = 0xDE;
	arbitraryTrailer[kPayloadSize + 1] = 0xAD;
	arbitraryTrailer[kPayloadSize + 2] = 0xBE;
	arbitraryTrailer[kPayloadSize + 3] = 0xEF;
	passed = RunCase("arbitrary-trailer", arbitraryTrailer, true) && passed;

	std::vector<unsigned char> damagedPayload = officialBlob;
	damagedPayload[0] ^= 0x01;
	passed = RunCase("damaged-payload", damagedPayload, false) && passed;

	std::vector<unsigned char> shortPayload(
		officialBlob.begin(),
		officialBlob.begin() + kPayloadSize - 1);
	passed = RunCase("short-payload", shortPayload, false) && passed;

	std::vector<unsigned char> extraByte = officialBlob;
	extraByte.push_back(0);
	passed = RunCase("extra-byte", extraByte, false) && passed;

	return passed ? 0 : 1;
}
