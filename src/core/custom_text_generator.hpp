#pragma once

#include "core/session_generator.hpp"

namespace weakkey::core {

class CustomTextGenerator final : public ISessionGenerator {
 public:
  explicit CustomTextGenerator(CustomTextRequest request) : request_(std::move(request)) {}
  Mode mode() const override { return Mode::Custom; }
  GeneratedSession generate(const GeneratorContext& ctx) const override;
  static std::string normalize(const CustomTextRequest& request);

 private:
  CustomTextRequest request_;
};

} // namespace weakkey::core
