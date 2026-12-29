#pragma once

#include <filesystem>
#include <memory>

#include "MissionMarks.h"

namespace dh {

/// The marks in a folder, one file for each vehicle. A file is replaced as a whole and is on the disk before save() returns, so
/// there is always the old one or the new one. The folder belongs to one program at a time: the system ends that when the program ends,
/// however it does
class MarkFiles : public MissionMarkStore
{
public:
    /// Makes the folder when it is not there
    explicit MarkFiles(std::filesystem::path folder);
    ~MarkFiles() override;
    MarkFiles(const MarkFiles &) = delete;
    MarkFiles &operator=(const MarkFiles &) = delete;

    std::string problem() const override { return _problem; }
    std::optional<MissionMarks> load(const std::string &uid) override;
    std::string save(const std::string &uid, const MissionMarks &marks) override;

    /// uid2- or uid1- and the number in hex: the number itself may hold any byte
    static std::string fileName(const std::string &uid);

private:
    struct Lock;

    const std::filesystem::path _folder;
    std::unique_ptr<Lock> _lock;
    std::string _problem;
};

} // namespace dh
