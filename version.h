#ifndef VERSION_H
#define VERSION_H

namespace AutoVersion{

	//Date Version Types
	static const char DATE[] = "22";
	static const char MONTH[] = "12";
	static const char YEAR[] = "2026";
	static const char UBUNTU_VERSION_STYLE[] =  "26.12";

	//Software Status
	static const char STATUS[] =  "Release";
	static const char STATUS_SHORT[] =  "r";

	//Standard Version Type
	static const long MAJOR  = 1;
	static const long MINOR  = 2;
	static const long BUILD  = 4;
	static const long REVISION  = 87;

	//Miscellaneous Version Types
	static const long BUILDS_COUNT  = 1375;
	#define RC_FILEVERSION 1,2,4,87
	#define RC_FILEVERSION_STRING "1, 2, 4, 87\0"
	static const char FULLVERSION_STRING [] = "1.2.4.87";

	//These values are to keep track of your versioning state, don't modify them.
	static const long BUILD_HISTORY  = 13;

}
#endif //VERSION_H
