#pragma once
#include "Config.hpp"
#include <string>
#include <iostream>

namespace Core {

class Init {
public:
    static bool init(const std::string& config_path = "config.ini") {
        Config& config = Config::instance();
        
        if (!config.load(config_path)) {
            std::cerr << "Warning: Failed to load config file: " << config_path 
                      << ". Using default values." << std::endl;
        } else {
            std::cout << "Loaded configuration from: " << config_path << std::endl;
        }
        
        return true;
    }

    static bool is_initialized() {
        return Config::instance().is_initialized();
    }
};

} // namespace Core

