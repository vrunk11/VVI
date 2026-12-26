/*
 * platform.c - files with UTF-8 names on every system
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 vrunk11
 */
#include "platform.h"

#ifdef _WIN32
#include <windows.h>

static int wide(const char *path, wchar_t *out, int size)
{
    return MultiByteToWideChar(CP_UTF8, 0, path, -1, out, size) > 0;
}

static int identify(const char *path, BY_HANDLE_FILE_INFORMATION *info)
{
    wchar_t name[32768];
    HANDLE file;
    int ok;

    if (!wide(path, name, 32768))
        return 0;
    file = CreateFileW(name, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return 0;
    ok = GetFileInformationByHandle(file, info) != 0;
    CloseHandle(file);
    return ok;
}

int vvi_file_exists(const char *path)
{
    wchar_t name[32768];
    return wide(path, name, 32768) && GetFileAttributesW(name) != INVALID_FILE_ATTRIBUTES;
}

int vvi_same_file(const char *a, const char *b)
{
    BY_HANDLE_FILE_INFORMATION x, y;

    return identify(a, &x) && identify(b, &y) &&
           x.dwVolumeSerialNumber == y.dwVolumeSerialNumber &&
           x.nFileIndexHigh == y.nFileIndexHigh && x.nFileIndexLow == y.nFileIndexLow;
}

void vvi_remove_file(const char *path)
{
    wchar_t name[32768];
    if (wide(path, name, 32768))
        DeleteFileW(name);
}

#else
#include <stdio.h>
#include <sys/stat.h>

int vvi_file_exists(const char *path)
{
    struct stat info;
    return stat(path, &info) == 0;
}

int vvi_same_file(const char *a, const char *b)
{
    struct stat x, y;

    return stat(a, &x) == 0 && stat(b, &y) == 0 &&
           x.st_dev == y.st_dev && x.st_ino == y.st_ino;
}

void vvi_remove_file(const char *path)
{
    remove(path);
}
#endif
