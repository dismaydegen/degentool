#pragma once

namespace vars {

	extern char playerName[18][64];
	extern char serverCommand[256];
	extern const char* mapList[26];
	extern const char* mapListDisplay[26];
	extern int selectedMap;
	extern const char* gamemodeListDisplay[12];
	extern const char* gamemodeList[12];
	extern int selectedGamemode;
	extern int maxPlayers;
	extern bool FFATeamFix;
	extern bool enableHostHotkeys;
	extern float sprintScale;
	extern float knockbackScale;
	extern float backSpeedScale;
	extern bool enableDepatchBounces;
	extern bool enableDepatchBouncesEasy;
	extern bool enableDepatchElevators;

	extern bool proneCap360;
	extern bool ladderCap360;

	extern bool zeroVelocityOnLoad;
}
