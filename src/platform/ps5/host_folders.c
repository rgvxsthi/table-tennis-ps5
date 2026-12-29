/**
 * host_folders.c — access(), statvfs(), and reading the names in a folder, for the PlayStation 5
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game. The console does not let an app call access() and opendir() of its library. stat(), open()
 * and getdents() do work, so these take their place. Its statvfs() crashes. An app may read and write all that it can see.
 */
#include "platform/platform.h"

#if TT_PLATFORM_PS5

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/param.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include "game_folder.h"

/* The name behind DIR in the library's header. */
struct _dirdesc {
    int  m_file;
    int  m_size;        /* of what is in m_data */
    int  m_offset;      /* of the next name in it */
    _Alignas(16) char m_data[0x10000];      /* getdents refuses 4 KB */
};

int access(const char* path, int mode)
{
    (void)mode;
    struct stat status;
    return stat(path, &status);
}

int _fstatfs(int file, void* status);

/* The console may write more than the header's structure has. The first members are the same in all versions. */
typedef union DriveStatus { struct statfs m_status; char m_room[0x1000]; } DriveStatus;

/** 0, or -1 if there is no such folder. The free space is 0 if the console does not tell it. */
static int ReadDrive(const char* path, DriveStatus* drive)
{
    memset(drive, 0, sizeof(*drive));
    const int file = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (file < 0) {
        return -1;
    }
    if (_fstatfs(file, drive) != 0 || drive->m_status.f_bavail < 0) {
        drive->m_status.f_bavail = 0;
    }
    close(file);
    return 0;
}

/** Only the sizes. Where the console does not tell the free space there is enough: a full drive shows itself when writing. */
int statvfs(const char* restrict path, struct statvfs* restrict status)
{
    enum { kUnknownBlocks = 0x40000, kUnknownBlockSize = 0x1000 };     /* 1 GB */

    DriveStatus drive;
    if (ReadDrive(path, &drive) != 0) {
        return -1;
    }
    const bool isKnown = drive.m_status.f_bavail > 0;
    memset(status, 0, sizeof(*status));
    status->f_bsize = status->f_frsize = isKnown ? drive.m_status.f_bsize : kUnknownBlockSize;
    status->f_blocks = isKnown ? drive.m_status.f_blocks : kUnknownBlocks;
    status->f_bfree = isKnown ? drive.m_status.f_bfree : kUnknownBlocks;
    status->f_bavail = isKnown ? (fsblkcnt_t)drive.m_status.f_bavail : kUnknownBlocks;
    return 0;
}

int64_t ps5_GetFreeSpace(const char* folder)
{
    DriveStatus drive;
    if (ReadDrive(folder, &drive) != 0 || drive.m_status.f_bavail == 0) {
        return -1;
    }
    return drive.m_status.f_bavail * (int64_t)drive.m_status.f_bsize;
}

DIR* opendir(const char* path)
{
    const int file = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (file < 0) {
        return NULL;
    }
    DIR* const directory = (DIR*)malloc(sizeof(DIR));
    if (directory == NULL) {
        close(file);
        errno = ENOMEM;
        return NULL;
    }
    directory->m_file = file;
    directory->m_size = directory->m_offset = 0;
    return directory;
}

struct dirent* readdir(DIR* directory)
{
    for (;;) {
        if (directory->m_offset >= directory->m_size) {
            directory->m_offset = 0;
            directory->m_size = getdents(directory->m_file, directory->m_data, sizeof(directory->m_data));
            if (directory->m_size <= 0) {
                directory->m_size = 0;
                return NULL;
            }
        }
        struct dirent* const entry = (struct dirent*)(directory->m_data + directory->m_offset);
        if (entry->d_reclen == 0) {
            directory->m_offset = directory->m_size;
            continue;
        }
        directory->m_offset += entry->d_reclen;
        if (entry->d_fileno != 0) {
            return entry;
        }
    }
}

void rewinddir(DIR* directory)
{
    lseek(directory->m_file, 0, SEEK_SET);
    directory->m_size = directory->m_offset = 0;
}

int closedir(DIR* directory)
{
    const int result = close(directory->m_file);
    free(directory);
    return result;
}

#endif
