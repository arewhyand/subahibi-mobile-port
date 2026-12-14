/* SPDX-License-Identifier: GPL-2.0-only */
#include <SDL.h>
#include <jni.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "bgi/android_prof.h"
#include "bgi/engine.h"
#include "bgi/gfx/touch_feedback.h"
#include "bgi/os.h"
#include "bgi/save_transfer.h"
#include "bgi/story_haptics.h"
#include "bgi/subahibi_install.h"
#include "bgi/update_notice.h"

JNIEXPORT jint JNICALL Java_org_subahibi_mobile_UpdateNotice_nativePublicBuild(JNIEnv* env, jclass type)
{
	(void)env;
	(void)type;
	return SUBAHIBI_PUBLIC_BUILD;
}

JNIEXPORT jint JNICALL Java_org_subahibi_mobile_UpdateNotice_nativeLatestBuild(JNIEnv* env, jclass type,
	jstring current, jstring tag, jstring asset)
{
	(void)type;
	jstring values[] = {current, tag, asset};
	const char* text[3] = {0};
	int i = 0;
	while(i < 3 && (text[i] = (*env)->GetStringUTFChars(env, values[i], NULL)))
		++i;
	int build = i == 3 ? UpdateNotice_Build(text[0], text[1], text[2], 0) : 0;
	while(i)
	{
		--i;
		(*env)->ReleaseStringUTFChars(env, values[i], text[i]);
	}
	return build;
}

extern int (*gPosixPathRedirect)(const char*, char*, size_t);
static char save_dir[1024];
static const char* save_edition;
static int save_preview;
enum { SAVE_IDLE, SAVE_ENGINE, SAVE_MAINTENANCE };
static SDL_atomic_t save_state;

static void AndroidStoryHaptics(const StoryHapticPulse_t* pulses, size_t count, const char* controller)
{
	enum { PULSE_LIMIT = 16, FIELDS = 6 };
	JNIEnv* env = SDL_AndroidGetJNIEnv();
	if(!env || !count || count > PULSE_LIMIT)
		return;
	jobject activity = SDL_AndroidGetActivity();
	if(!activity)
		return;
	jclass type = (*env)->GetObjectClass(env, activity);
	jmethodID play = type ? (*env)->GetMethodID(env, type, "playStoryHaptics", "([ILjava/lang/String;)V") : NULL;
	if(play)
	{
		jint values[PULSE_LIMIT * FIELDS];
		for(size_t i = 0; i < count; ++i)
		{
			values[i * FIELDS] = pulses[i].startMs;
			values[i * FIELDS + 1] = pulses[i].durationMs;
			values[i * FIELDS + 2] = pulses[i].strength;
			values[i * FIELDS + 3] = pulses[i].sharpness;
			values[i * FIELDS + 4] = pulses[i].attackMs;
			values[i * FIELDS + 5] = pulses[i].releaseMs;
		}
		jsize length = (jsize)(count * FIELDS);
		jintArray pattern = (*env)->NewIntArray(env, length);
		if(pattern)
		{
			(*env)->SetIntArrayRegion(env, pattern, 0, length, values);
			if(!(*env)->ExceptionCheck(env))
			{
				jstring target = controller ? (*env)->NewStringUTF(env, controller) : NULL;
				if(!(*env)->ExceptionCheck(env))
					(*env)->CallVoidMethod(env, activity, play, pattern, target);
				(*env)->DeleteLocalRef(env, target);
			}
			(*env)->DeleteLocalRef(env, pattern);
		}
	}
	/* A missing actuator or Java bridge must never stop the story VM. */
	if((*env)->ExceptionCheck(env))
		(*env)->ExceptionClear(env);
	(*env)->DeleteLocalRef(env, type);
	(*env)->DeleteLocalRef(env, activity);
}

static void AndroidTouchHaptic(int kind)
{
	JNIEnv* env = SDL_AndroidGetJNIEnv();
	if(!env)
		return;
	jobject activity = SDL_AndroidGetActivity();
	if(!activity)
		return;
	jclass type = (*env)->GetObjectClass(env, activity);
	jmethodID play = type ? (*env)->GetMethodID(env, type, "playTouchHaptic", "(I)V") : NULL;
	if(play)
		(*env)->CallVoidMethod(env, activity, play, (jint)kind);
	if((*env)->ExceptionCheck(env))
		(*env)->ExceptionClear(env);
	(*env)->DeleteLocalRef(env, type);
	(*env)->DeleteLocalRef(env, activity);
}

JNIEXPORT jintArray JNICALL Java_org_subahibi_mobile_SaveTransfers_nativeTakeRequest(
	JNIEnv* env, jclass type)
{
	(void)type;
	int profile, slot;
	int command = SaveTransferUI_TakeRequest(&profile, &slot);
	if(!command)
		return NULL;
	jint values[] = {command, profile, slot};
	jintArray result = (*env)->NewIntArray(env, 3);
	if(result)
		(*env)->SetIntArrayRegion(env, result, 0, 3, values);
	return result;
}

JNIEXPORT jobjectArray JNICALL Java_org_subahibi_mobile_SaveTransfers_nativeProfileInfo(
	JNIEnv* env, jclass type)
{
	(void)type;
	if(SDL_AtomicGet(&save_state) != SAVE_ENGINE || !save_edition)
		return NULL;
	jclass string = (*env)->FindClass(env, "java/lang/String");
	if(!string)
		return NULL;
	jobjectArray result = (*env)->NewObjectArray(env, 3, string, NULL);
	if(!result)
		return NULL;
	const char* alias = strrchr(save_dir, '/');
	const char* values[] = {save_edition, alias ? alias + 1 : save_dir, save_preview ? "1" : ""};
	for(int i = 0; i < 3; ++i)
	{
		jstring value = (*env)->NewStringUTF(env, values[i]);
		if(!value)
			return NULL;
		(*env)->SetObjectArrayElement(env, result, i, value);
		(*env)->DeleteLocalRef(env, value);
	}
	return result;
}

JNIEXPORT void JNICALL Java_org_subahibi_mobile_SaveTransfers_nativeSetSlots(
	JNIEnv* env, jclass type, jintArray slots)
{
	(void)type;
	jsize count = (*env)->GetArrayLength(env, slots);
	jint results[1000];
	if(count > 1000)
		count = 1000;
	if(count)
		(*env)->GetIntArrayRegion(env, slots, 0, count, results);
	SaveTransferUI_SetSlots(results, count);
}

JNIEXPORT void JNICALL Java_org_subahibi_mobile_SaveTransfers_nativeImportReady(
	JNIEnv* env, jclass type, jstring name)
{
	(void)type;
	const char* text = name ? (*env)->GetStringUTFChars(env, name, NULL) : NULL;
	if(text)
	{
		SaveTransferUI_ImportReady(text);
		(*env)->ReleaseStringUTFChars(env, name, text);
	}
}

JNIEXPORT void JNICALL Java_org_subahibi_mobile_SaveTransfers_nativeSlotImported(JNIEnv* env, jclass type, jint slot)
{
	(void)env;
	(void)type;
	SaveTransferUI_SlotImported(slot);
}

JNIEXPORT void JNICALL Java_org_subahibi_mobile_SaveTransfers_nativeFinish(
	JNIEnv* env, jclass type, jstring message)
{
	(void)type;
	const char* text = message ? (*env)->GetStringUTFChars(env, message, NULL) : NULL;
	SaveTransferUI_Finish(text);
	if(text)
		(*env)->ReleaseStringUTFChars(env, message, text);
}

JNIEXPORT void JNICALL Java_org_subahibi_mobile_PlayerActivity_nativeStopForSaveTransfer(
	JNIEnv* env, jclass type)
{
	(void)env;
	(void)type;
	Sdl_RequestSaveTransferQuit();
}

JNIEXPORT jboolean JNICALL Java_org_subahibi_mobile_SaveTransfers_nativeClaimOfflineTransfer(
	JNIEnv* env, jclass type)
{
	(void)env;
	(void)type;
	return SDL_AtomicCAS(&save_state, SAVE_IDLE, SAVE_MAINTENANCE) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL Java_org_subahibi_mobile_SaveTransfers_nativeReleaseOfflineTransfer(
	JNIEnv* env, jclass type)
{
	(void)env;
	(void)type;
	SDL_AtomicCAS(&save_state, SAVE_MAINTENANCE, SAVE_IDLE);
}

JNIEXPORT jint JNICALL Java_org_subahibi_mobile_SaveTransfers_nativeTransfer(
	JNIEnv* env, jclass type, jint action, jstring folder, jstring profile, jstring source, jstring name, jint slot)
{
	(void)type;
	const char* dir = (*env)->GetStringUTFChars(env, folder, NULL);
	const char* id = (*env)->GetStringUTFChars(env, profile, NULL);
	const char* path = (*env)->GetStringUTFChars(env, source, NULL);
	const char* file = (*env)->GetStringUTFChars(env, name, NULL);
	int result = 0;
	if(dir && id && path && file)
	{
		if(action == 0)
			result = SaveTransfer_Validate(path, id, file);
		else if(action == 1 || action == 4)
			result = SaveTransfer_ImportSlot(dir, id, path, file, slot, action == 4);
		else if(action == 2 && SDL_AtomicGet(&save_state) == SAVE_MAINTENANCE)
			result = SaveTransfer_ReplaceProgress(dir, id, path);
		else if(action == 3 && SDL_AtomicGet(&save_state) == SAVE_MAINTENANCE)
			result = SaveTransfer_ImportIncludedFvhd(dir, id, path, file);
	}
	if(file) (*env)->ReleaseStringUTFChars(env, name, file);
	if(path) (*env)->ReleaseStringUTFChars(env, source, path);
	if(id) (*env)->ReleaseStringUTFChars(env, profile, id);
	if(dir) (*env)->ReleaseStringUTFChars(env, folder, dir);
	return result;
}

JNIEXPORT jint JNICALL Java_org_subahibi_mobile_SaveTransfers_nativeExportSlot(JNIEnv* env, jclass type,
	jstring root, jstring profile, jstring source, jstring destination)
{
	(void)type;
	const char* directory = (*env)->GetStringUTFChars(env, root, NULL);
	const char* id = (*env)->GetStringUTFChars(env, profile, NULL);
	const char* path = (*env)->GetStringUTFChars(env, source, NULL);
	const char* output = (*env)->GetStringUTFChars(env, destination, NULL);
	const char* name = path ? strrchr(path, '/') : NULL;
	int result = directory && id && name && output && SaveTransfer_ExportSlot(directory, id, path, name + 1, output);
	if(output) (*env)->ReleaseStringUTFChars(env, destination, output);
	if(path) (*env)->ReleaseStringUTFChars(env, source, path);
	if(id) (*env)->ReleaseStringUTFChars(env, profile, id);
	if(directory) (*env)->ReleaseStringUTFChars(env, root, directory);
	return result;
}

static int SaveTransferProfile(const char* profile)
{
	static const char* profiles[] = {"fvhd-en", "fvhd-ja", "steam-en", "steam-full-en"};
	for(size_t i = 0; i < sizeof profiles / sizeof profiles[0]; ++i)
		if(strcmp(profile, profiles[i]) == 0)
			return (int)i + 1;
	return 0;
}

static int RedirectSave(const char* path, char* out, size_t size)
{
	const size_t first = strcspn(path, "/");
	int length;
	if(first == 8 && strncasecmp(path, "UserData", 8) == 0)
		length = snprintf(out, size, "%s/UserData%s", save_dir, path + first);
	else if(strcasecmp(path, "BGI.gdb") == 0)
		length = snprintf(out, size, "%s/BGI.gdb", save_dir);
	else
		return 0;
	/* The POSIX file calls reject an empty path. Keep invalid saves from
	 * falling through to the resource directory. */
	if(size && (length < 0 || (size_t)length >= size))
		out[0] = 0;
	return 1;
}

JNIEXPORT jint JNICALL Java_org_subahibi_mobile_GameImport_inspectSteam(
    JNIEnv* env, jclass type, jstring path)
{
    const char* folder;
    SubahibiSteamInstall_t installation;
    (void)type;
    if(!path || !(folder = (*env)->GetStringUTFChars(env, path, NULL)))
        return SUBAHIBI_STEAM_UNRECOGNIZED;
    installation = Subahibi_InspectSteam(folder);
    if(installation == SUBAHIBI_STEAM_UNRECOGNIZED && !Subahibi_HasKnownFvhdBootstrap(folder))
    {
        (*env)->ReleaseStringUTFChars(env, path, folder);
        return -1;
    }
    (*env)->ReleaseStringUTFChars(env, path, folder);
    return (jint)installation;
}

JNIEXPORT jstring JNICALL Java_org_subahibi_mobile_GameImport_japaneseSetupText(
	JNIEnv* env, jclass type, jstring value)
{
	(void)type;
	const char* text = value ? (*env)->GetStringUTFChars(env, value, NULL) : NULL;
	if(!text)
		return NULL;
	jstring result = (*env)->NewStringUTF(env, Subahibi_JapaneseSetupText(text));
	(*env)->ReleaseStringUTFChars(env, value, text);
	return result;
}

JNIEXPORT jstring JNICALL Java_org_subahibi_mobile_GameImport_fvhdArchiveName(
    JNIEnv* env, jclass type, jint index)
{
    (void)type;
    const char* name = Subahibi_FvhdArchiveName((unsigned int)index);
    return name ? (*env)->NewStringUTF(env, name) : NULL;
}

JNIEXPORT jintArray JNICALL Java_org_subahibi_mobile_GameImport_readSetupArt(
    JNIEnv* env, jclass type, jstring path, jint width, jint height, jboolean logo, jboolean steam)
{
    (void)type;
    if(!path || width <= 0 || width > 1280 || height <= 0 || height > 960)
        return NULL;
    const char* folder = (*env)->GetStringUTFChars(env, path, NULL);
    if(!folder)
        return NULL;
    jintArray result = (*env)->NewIntArray(env, width * height);
    jint* pixels = result ? (*env)->GetIntArrayElements(env, result, NULL) : NULL;
    int ready = pixels && (logo ? Subahibi_SetupLogo(folder, steam, (uint32_t*)pixels, width, height) :
        Subahibi_SetupArtwork(folder, (uint32_t*)pixels, width, height));
    if(pixels)
        (*env)->ReleaseIntArrayElements(env, result, pixels, ready ? 0 : JNI_ABORT);
    (*env)->ReleaseStringUTFChars(env, path, folder);
    return ready ? result : NULL;
}

static void AndroidReturnToSetup(void)
{
	JNIEnv* env = SDL_AndroidGetJNIEnv();
	jobject activity = env ? SDL_AndroidGetActivity() : NULL;
	if(!activity)
		return;
	jclass type = (*env)->GetObjectClass(env, activity);
	if(type)
	{
		jmethodID open = (*env)->GetMethodID(env, type, "returnToGameSetup", "()V");
		if(open)
			(*env)->CallVoidMethod(env, activity, open);
		(*env)->DeleteLocalRef(env, type);
	}
	(*env)->DeleteLocalRef(env, activity);
}

int main(int argc, char** argv)
{
	const char* files = SDL_AndroidGetInternalStoragePath();
	char path[1024];
	char profile_folder[1024];
	char options[128];
	int preview, skip_intro;
	int steam_reading = 0;
	int result;
	SubahibiSteamInstall_t steam;
	const char* profile;
	if(argc < 2 || !files)
		return 1;

	snprintf(path, sizeof path, "%s/bgi.log", files);
	if(freopen(path, "a", stderr))
		setvbuf(stderr, NULL, _IOLBF, 0);
	AndroidProf_Begin();
	setenv("HOME", files, 1);
	setenv("BGI_FILES_DIR", files, 1);
	snprintf(path, sizeof path, "%s/debug-audio", files);
	if(access(path, F_OK) == 0)
		setenv("BGI_SND_DEBUG", "1", 1);
	snprintf(path, sizeof path, "%s/debug-load", files);
	if(access(path, F_OK) == 0)
		setenv("BGI_LOAD_TRACE", "1", 1);
	snprintf(path, sizeof path, "%s/debug-reading", files);
	if(access(path, F_OK) == 0)
		setenv("BGI_READING_TRACE", "1", 1);
	snprintf(path, sizeof path, "%s/debug-preview", files);
	preview = access(path, F_OK) == 0;
	snprintf(path, sizeof path, "%s/debug-preview-show-intro", files);
	skip_intro = preview && access(path, F_OK) != 0;
	unsetenv("BGI_PREVIEW_PRESENTATION");
	unsetenv("BGI_PREVIEW_TEST_RESUME");
	if(preview)
	{
		setenv("BGI_PREVIEW_PRESENTATION", "1", 1);
		snprintf(path, sizeof path, "%s/debug-preview-test-resume", files);
		if(access(path, F_OK) == 0)
			setenv("BGI_PREVIEW_TEST_RESUME", "1", 1);
		snprintf(path, sizeof path, "%s/debug-preview-save-layout", files);
		int current_driver = unlink(path) == 0;
		snprintf(path, sizeof path, "%s/debug-preview-steam-reading", files);
		steam_reading = unlink(path) == 0 && current_driver;
		snprintf(path, sizeof path, "%s/preview-reading-picture", files);
		unlink(path);
		snprintf(path, sizeof path, "%s/preview-save-panel", files);
		unlink(path);
		snprintf(path, sizeof path, "%s/preview-controls", files);
		unlink(path);
		snprintf(path, sizeof path, "%s/preview-opening.request", files);
		unlink(path);
	}
	snprintf(path, sizeof path, "%s/.config", files);
	mkdir(path, 0700);
	steam = Subahibi_InspectSteam(argv[1]);
	if(steam == SUBAHIBI_STEAM_INCOMPLETE)
	{
		fprintf(stderr, "bgi: Steam game archives are incomplete or the full content patch was partially applied\n");
		return 1;
	}
	if(steam == SUBAHIBI_STEAM_UNRECOGNIZED && !Subahibi_HasKnownFvhdBootstrap(argv[1]))
	{
		fprintf(stderr, "bgi: unrecognized installation; save profiles were not opened\n");
		return 1;
	}
	profile = Subahibi_SteamSaveProfile(steam);
	if(!profile)
		profile = argc > 2 && strcmp(argv[2], "ja") == 0 ? "fvhd-ja" : "fvhd-en";
	const char* edition = profile;
	if(preview && strcmp(profile, "fvhd-en") == 0)
	{
		static const struct
		{
			const char* marker;
			const char* profile;
		} checkpoints[] = {
			{"keyconfig", "preview-fvhd-en-keyconfig"},
			{"bonus-reading", "preview-fvhd-en-bonus-reading"},
			{"route-choice", "preview-fvhd-en-route-choice"},
			{"completed", "preview-fvhd-en-completed"},
			{"first-chapter", "preview-fvhd-en-first-chapter"},
			{"fresh", "preview-fvhd-en-fresh"},
			{"reading", "preview-fvhd-en-reading"},
			{"fvhd-session", "preview-fvhd-en"},
		};
		profile = "preview-fvhd-en";
		for(size_t i = 0; i < sizeof checkpoints / sizeof checkpoints[0]; i++)
		{
			snprintf(path, sizeof path, "%s/debug-preview-%s", files, checkpoints[i].marker);
			if(access(path, F_OK) == 0)
			{
				profile = checkpoints[i].profile;
				fprintf(stderr, "bgi: preview save profile %s\n", profile);
				break;
			}
		}
	}
	/* Keep Steam's reading, route and Extras checkpoints separate from
	 * the ordinary game and the preview's normal saves. */
	int steam_preview = preview && steam != SUBAHIBI_STEAM_UNRECOGNIZED;
	int japanese_preview = preview && strcmp(profile, "fvhd-ja") == 0;
	const char* progress = "";
	if(steam_preview && steam_reading)
		progress = "-reading";
	else if(steam_preview)
	{
		snprintf(path, sizeof path, "%s/debug-preview-steam-extras", files);
		if(access(path, F_OK) == 0)
			progress = "-extras";
		else
		{
			snprintf(path, sizeof path, "%s/debug-preview-steam-route", files);
			if(access(path, F_OK) == 0)
				progress = "-route";
			else
			{
				snprintf(path, sizeof path, "%s/debug-preview-keyconfig", files);
				if(access(path, F_OK) == 0)
					progress = "-keyconfig";
			}
		}
	}
	if(snprintf(profile_folder, sizeof profile_folder, "%s/%s%s%s", files,
		steam_preview || japanese_preview ? "preview-" : "", profile, progress) >= (int)sizeof profile_folder ||
		strlen(profile_folder) + sizeof "/UserData" > sizeof path ||
		!SDL_AtomicCAS(&save_state, SAVE_IDLE, SAVE_ENGINE))
		return 1;
	strcpy(save_dir, profile_folder);
	save_edition = edition;
	save_preview = preview;
	if(steam_preview)
	{
		setenv("BGI_READING_TRACE", "1", 1);
		fprintf(stderr, "bgi: preview save profile preview-%s%s\n", profile, progress);
	}
	if(japanese_preview)
		fprintf(stderr, "bgi: preview save profile preview-fvhd-ja\n");
	mkdir(save_dir, 0700);
	strcpy(path, save_dir);
	strcat(path, "/UserData");
	mkdir(path, 0700);

	if(!OS_SetGameDir(argv[1]) || !OS_Init())
	{
		fprintf(stderr, "bgi: could not open the Android game directory\n");
		SDL_AtomicSet(&save_state, SAVE_IDLE);
		return 1;
	}
	gPosixPathRedirect = RedirectSave;
	SaveTransferUI_Configure(preview ? 1u : 0x1fu, SaveTransferProfile(edition));
	snprintf(options, sizeof options, "%s%s%s",
		steam == SUBAHIBI_STEAM_UNRECOGNIZED ? "--engine=1.647 --subahibi-chapter-menu" : "",
		skip_intro ? " --skip-maker-logo" : "",
		strcmp(profile, "fvhd-ja") != 0 ? " --mobile-reading" : " --mobile-japanese");
	StoryHaptics_SetSink(AndroidStoryHaptics);
	TouchFeedback_SetHapticSink(AndroidTouchHaptic);
	result = Engine_Main(options);
	TouchFeedback_SetHapticSink(NULL);
	StoryHaptics_SetSink(NULL);
	// An in-game Exit may stop the VM before it closes the SDL window.
	// Tear down on this thread while it still owns the renderer and surface.
	OS_WindowDestroy();
	gPosixPathRedirect = NULL;
	OS_Shutdown();
	SDL_AtomicSet(&save_state, SAVE_IDLE);
	if(result == ENGINE_EXIT_SETUP)
		AndroidReturnToSetup();
	return result;
}
