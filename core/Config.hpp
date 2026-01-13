#pragma once
#include <string>
#include <cstddef>
#include <fstream>
#include <unordered_map>
#include <algorithm>
#include <cctype>

namespace Core {

class Config {
private:
    std::unordered_map<std::string, std::string> config_map_;
    bool initialized_{false};

    Config() = default;
    
    static std::string trim(const std::string& str) {
        size_t first = str.find_first_not_of(" \t");
        if (first == std::string::npos) return "";
        size_t last = str.find_last_not_of(" \t");
        return str.substr(first, (last - first + 1));
    }


public:
    static Config& instance() {
        static Config inst;
        return inst;
    }

    bool load(const std::string& config_path) {
        std::ifstream file(config_path);
        if (!file.is_open()) {
            return false;
        }

        std::string line;
        while (std::getline(file, line)) {
            size_t comment_pos = line.find('#');
            if (comment_pos != std::string::npos) {
                line = line.substr(0, comment_pos);
            }

            line = trim(line);
            if (line.empty()) continue;

            size_t eq_pos = line.find('=');
            if (eq_pos == std::string::npos) continue;

            std::string key = trim(line.substr(0, eq_pos));
            std::string value = trim(line.substr(eq_pos + 1));

            if (!key.empty() && !value.empty()) {
                config_map_[key] = value;
            }
        }

        initialized_ = true;
        return true;
    }

    std::string get_string(const std::string& key, const std::string& default_value = "") const {
        auto it = config_map_.find(key);
        if (it != config_map_.end()) {
            return it->second;
        }
        return default_value;
    }

    int get_int(const std::string& key, int default_value = 0) const {
        auto it = config_map_.find(key);
        if (it != config_map_.end()) {
            try {
                return std::stoi(it->second);
            } catch (...) {
                return default_value;
            }
        }
        return default_value;
    }

    size_t get_size(const std::string& key, size_t default_value = 0) const {
        auto it = config_map_.find(key);
        if (it != config_map_.end()) {
            try {
                return std::stoull(it->second);
            } catch (...) {
                return default_value;
            }
        }
        return default_value;
    }

    bool get_bool(const std::string& key, bool default_value = false) const {
        auto it = config_map_.find(key);
        if (it != config_map_.end()) {
            std::string value = it->second;
            std::transform(value.begin(), value.end(), value.begin(), ::tolower);
            if (value == "true" || value == "1" || value == "yes") {
                return true;
            } else if (value == "false" || value == "0" || value == "no") {
                return false;
            }
        }
        return default_value;
    }

    bool is_initialized() const { return initialized_; }
};

} // namespace Core
