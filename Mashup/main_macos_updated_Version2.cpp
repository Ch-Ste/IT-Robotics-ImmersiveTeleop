// Add to handle_client() function:

bool is_left = (request.find("/video_left") != std::string::npos);
bool is_right = (request.find("/video_right") != std::string::npos);

// Parse optional resolution parameter (default 1920x1080)
std::string resolution = "1920x1080";
size_t res_idx = request.find("res=");
if (res_idx != std::string::npos) {
  resolution = request.substr(res_idx + 4, 9); // e.g., "1920x1080"
}

// Parse and set resolution
int width = 1920, height = 1080;
if (resolution == "1280x720") { width = 1280; height = 720; }
else if (resolution == "640x480") { width = 640; height = 480; }

// Resize frame before encoding
cv::Mat resized;
cv::resize(img, resized, cv::Size(width, height));

// Then encode and send...