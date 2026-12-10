/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/update_notice.h"
#include <string.h>

static int ReadNumber(const char** text)
{
	const char* p = *text;
	if(*p < '0' || *p > '9')
		return -1;
	int number = 0;
	do
	{
		if(number > 99999)
			return -1;
		number = number * 10 + (*p++ - '0');
	} while(*p >= '0' && *p <= '9');
	*text = p;
	return number;
}

static int ReadVersion(const char** text, int version[3])
{
	for(int i = 0; i < 3; ++i)
	{
		if(i && *(*text)++ != '.')
			return 0;
		version[i] = ReadNumber(text);
		if(version[i] < 0)
			return 0;
	}
	return 1;
}

int UpdateNotice_Build(const char* installedVersion, const char* releaseTag, const char* assetName, int ios)
{
	static const char prefix[] = "SubaHibi-";
	int current[3], release[3];
	if(!installedVersion || !releaseTag || !assetName ||
		!ReadVersion(&installedVersion, current) || *installedVersion ||
		strncmp(assetName, prefix, sizeof prefix - 1))
		return 0;

	if(*releaseTag == 'v')
		++releaseTag;
	const char* versionStart = releaseTag;
	if(!ReadVersion(&releaseTag, release))
		return 0;
	size_t versionLength = (size_t)(releaseTag - versionStart);
	const char* buildStart = assetName + sizeof prefix - 1;
	if(strncmp(buildStart, versionStart, versionLength) ||
		strncmp(buildStart + versionLength, "-build", 6))
		return 0;
	buildStart += versionLength + 6;
	int build = ReadNumber(&buildStart);
	if(build <= 0 || strcmp(buildStart, ios ? "-iOS.ipa" : "-Android.apk"))
		return 0;
	if(*releaseTag)
	{
		if(strncmp(releaseTag, "-build", 6))
			return 0;
		releaseTag += 6;
		if(*releaseTag == '.') ++releaseTag;
		if(ReadNumber(&releaseTag) != build || *releaseTag)
			return 0;
	}
	for(int i = 0; i < 3; ++i)
		if(release[i] != current[i])
			return release[i] > current[i] ? build : 0;
	return build > SUBAHIBI_PUBLIC_BUILD ? build : 0;
}
