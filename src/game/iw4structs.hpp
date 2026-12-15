#pragma once

namespace iw4 {

	struct weapon_complete_def_t {
		const char* name;           
		void*       weaponDef;
		const char* localizedName; 
		const unsigned short* hideTags;
	};
}

