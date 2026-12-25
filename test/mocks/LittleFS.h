#pragma once

#include "FS.h"
#include <map>
#include <string>

class MockLittleFS {
public:
    std::map<std::string, std::string> files;
    uint64_t generation = 0;

    bool mounted = false;
    bool hasPartitionLabel = false;
    std::string partitionLabel;
    bool mountFail = false;
    bool writeFail = false;
    bool partialWriteFail = false;
    bool readFail = false;
    int  readFailAfter = -1;
    int  seekFailAfter = -1;
    bool formatFail = false;
    bool postFormatMountFail = false;
    bool removeFail = false;
    std::string removeFailPath;
    std::string openFailPath;
    bool renameFail = false;
    bool bufferedSize = true;
    size_t maxTotalBytes = 0;
    size_t openFileCount = 0;
    size_t maxOpenFiles = 5; // Matches ESP32 LittleFS default max_open_files

    void reset() {
        mounted = false;
        hasPartitionLabel = false;
        partitionLabel.clear();
        mountFail = false;
        writeFail = false;
        partialWriteFail = false;
        readFail = false;
        readFailAfter = -1;
        seekFailAfter = -1;
        formatFail = false;
        postFormatMountFail = false;
        removeFail = false;
        removeFailPath.clear();
        openFailPath.clear();
        renameFail = false;
        bufferedSize = true;
        maxTotalBytes = 0;
        openFileCount = 0;
        maxOpenFiles = 5;
        files.clear();
        generation++;
    }

    bool begin(bool formatOnFail = true, const char* basePath = "/littlefs",
               uint8_t maxOpenFilesArg = 10, const char* label = "spiffs") {
        (void)basePath;
        (void)maxOpenFilesArg;
        if (label && label[0] != '\0') {
            hasPartitionLabel = true;
            partitionLabel = label;
        }
        if (mountFail) {
            if (formatOnFail && !formatFail) {
                files.clear();
                generation++;
                openFileCount = 0;
                mountFail = false;
                writeFail = false;
                partialWriteFail = false;
                readFail = false;
                readFailAfter = -1;
                seekFailAfter = -1;
                postFormatMountFail = false;
                removeFail = false;
                removeFailPath.clear();
                openFailPath.clear();
                renameFail = false;
                bufferedSize = true;
                maxTotalBytes = 0;
                mounted = true;
                return true;
            }
            mounted = false;
            return false;
        }
        mounted = true;
        return true;
    }

    bool format() {
        // Mirrors Arduino-ESP32 Core 3.x: LittleFSFS::format() passes partitionLabel_
        // to esp_littlefs_format(), which fails if end() cleared it or begin() never ran.
        if (!hasPartitionLabel || partitionLabel.empty()) return false;
        return formatPartition(partitionLabel.c_str());
    }

    bool formatPartition(const char* label) {
        if (!label || label[0] == '\0' || mounted || formatFail) return false;
        files.clear();
        generation++;
        openFileCount = 0;
        mountFail = postFormatMountFail;
        postFormatMountFail = false;
        writeFail = false;
        partialWriteFail = false;
        readFail = false;
        readFailAfter = -1;
        seekFailAfter = -1;
        removeFail = false;
        removeFailPath.clear();
        openFailPath.clear();
        renameFail = false;
        bufferedSize = true;
        maxTotalBytes = 0;
        return true;
    }

    void end() {
        mounted = false;
        hasPartitionLabel = false;
        partitionLabel.clear();
    }

    File open(const char* path, const char* mode = "r") {
        if (!mounted || !path || path[0] != '/') return File();
        if (!openFailPath.empty() && openFailPath == path) return File();
        if (maxOpenFiles > 0 && openFileCount >= maxOpenFiles) return File();
        std::string p(path);
        std::string m(mode ? mode : "r");

        if (m == "w") {
            files[p] = "";
            openFileCount++;
            return File(p, m, &files, &generation, generation, &writeFail, nullptr, &bufferedSize, &partialWriteFail, nullptr, &maxTotalBytes, &openFileCount);
        } else if (m == "a") {
            if (files.find(p) == files.end()) {
                files[p] = "";
            }
            openFileCount++;
            return File(p, m, &files, &generation, generation, &writeFail, nullptr, &bufferedSize, &partialWriteFail, nullptr, &maxTotalBytes, &openFileCount);
        } else {
            // Read mode
            auto it = files.find(p);
            if (it == files.end()) return File();
            openFileCount++;
            return File(p, m, &files, &generation, generation, nullptr, &readFail, &bufferedSize, nullptr, &readFailAfter, nullptr, &openFileCount, &seekFailAfter);
        }
    }

    bool remove(const char* path) {
        if (!mounted || !path || path[0] != '/' || removeFail || (!removeFailPath.empty() && removeFailPath == path)) return false;
        return files.erase(path) > 0;
    }

    bool rename(const char* from, const char* to) {
        if (!mounted || !from || !to || from[0] != '/' || to[0] != '/' || renameFail) return false;
        auto it = files.find(from);
        if (it == files.end()) return false;
        if (std::string(from) == std::string(to)) return true;
        files[to] = it->second;
        files.erase(it);
        return true;
    }

    bool exists(const char* path) {
        if (!mounted || !path || path[0] != '/') return false;
        return files.find(path) != files.end();
    }
};

extern MockLittleFS LittleFS;
