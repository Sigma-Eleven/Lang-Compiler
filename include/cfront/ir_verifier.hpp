#pragma once

#include "cfront/diagnostic.hpp"
#include "cfront/tac_types.hpp"

#include <memory>

namespace cfront
{

class IrVerifier;
class IrVerificationResult;

class VerifiedTacProgram
{
public:
    VerifiedTacProgram(const VerifiedTacProgram &) = default;
    VerifiedTacProgram &operator=(const VerifiedTacProgram &) = default;
    VerifiedTacProgram(VerifiedTacProgram &&) noexcept = default;
    VerifiedTacProgram &operator=(VerifiedTacProgram &&) noexcept = default;

    const TacProgram &program() const noexcept;

private:
    explicit VerifiedTacProgram(TacProgram program);

    TacProgram program_;

    friend class IrVerifier;
};

class IrVerificationResult
{
public:
    IrVerificationResult(const IrVerificationResult &) = delete;
    IrVerificationResult &operator=(const IrVerificationResult &) = delete;
    IrVerificationResult(IrVerificationResult &&other) noexcept;
    IrVerificationResult &operator=(IrVerificationResult &&other) noexcept;

    bool succeeded() const noexcept;
    explicit operator bool() const noexcept;
    const DiagnosticList &diagnostics() const noexcept;
    const VerifiedTacProgram *verifiedProgram() const noexcept;
    std::unique_ptr<VerifiedTacProgram> takeVerifiedProgram() noexcept;

private:
    explicit IrVerificationResult(VerifiedTacProgram program);
    explicit IrVerificationResult(DiagnosticList diagnostics);

    std::unique_ptr<VerifiedTacProgram> program_;
    DiagnosticList diagnostics_;

    friend class IrVerifier;
};

class IrVerifier
{
public:
    IrVerificationResult verify(const TacProgram &program) const;
};

} // namespace cfront
