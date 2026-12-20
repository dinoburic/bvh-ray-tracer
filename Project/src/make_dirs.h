#ifndef MAKE_DIRS_H
#define MAKE_DIRS_H
//==============================================================================================
// Creating folders for output files (raytracer --out, interactive / animation PNG files).
//==============================================================================================

#include <string>

#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#endif


// Creates every folder along the path (like "mkdir -p"). Folders that exist are left alone.
inline void make_dirs(const std::string& path) {
    for (size_t i = 1; i <= path.size(); i++) {
        if (i == path.size() || path[i] == '/' || path[i] == '\\') {
            std::string part = path.substr(0, i);
#ifdef _WIN32
            _mkdir(part.c_str());
#else
            mkdir(part.c_str(), 0755);
#endif
        }
    }
}

// Creates the folders of a file path, e.g. "output/frames" for "output/frames/a.png".
inline void make_parent_dirs(const std::string& file_path) {
    const size_t slash = file_path.find_last_of("/\\");
    if (slash != std::string::npos && slash > 0)
        make_dirs(file_path.substr(0, slash));
}


#endif
