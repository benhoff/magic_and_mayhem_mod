#pragma once
#include "surface_copy.hpp"
#include <QByteArray>
#include <array>
#include <algorithm>
#include <functional>

namespace mnm::render {
class CommandCopyDiagnostics;
constexpr qint64 maxCommandBytes=64*1024*1024;
enum class CommandStreamMode {Bounded,Streaming};
constexpr qint64 maxStreamingRecordBytes=12+28+2048*2048*4;
constexpr qint64 maxStreamingAppendBytes=65536;
struct SurfaceCommand {
    unsigned operation=0,sequence=0,version=1;
    std::array<std::uint32_t,13> words{};
    Image image;
    std::vector<std::uint8_t> coverage;
    PixelFormat format;
    std::vector<Rgb> colors;
    std::vector<Rect> regions;
    QByteArray expected;
};
// Complete bounded streams only. Validate ordering, handles and geometry before GL.
std::vector<SurfaceCommand> decodeCommands(const QByteArray& data);
// Stateful framing; streaming bounds retained data rather than session totals.
class CommandDecoder final {
public:
    explicit CommandDecoder(CommandStreamMode mode=CommandStreamMode::Bounded);
    ~CommandDecoder();
    CommandDecoder(const CommandDecoder&)=delete;
    CommandDecoder& operator=(const CommandDecoder&)=delete;
    std::vector<SurfaceCommand> append(const QByteArray& bytes);
    void finish();
    void abort();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
struct CommandCpuTiming {
    std::uint64_t samples=0;
    double totalMs=0,maxMs=0;
    void add(double ms){++samples;totalMs+=ms;maxMs=std::max(maxMs,ms);}
};
struct CommandDisplayState {
    std::uint64_t generation=0;
    bool sealed=false,worldOutput=false,currentReady=false;
    std::uint64_t sealedSourceGeneration=0;
};
struct CommandResult {
    QByteArray native;
    QImage presentation;
    unsigned displayMode=0,displaySurface=0;
    std::uint64_t displaySealedGeneration=0,displayWorldGeneration=0;
    unsigned commands=0,checks=0,presents=0,colorChecks=0,skippedChecks=0,skippedColorChecks=0;
    unsigned commandStreamVersion=0; // decoded command metadata, not ring version
    unsigned surfaceCopies=0,surfaceCopyFailures=0,resultChecks=0,skippedResultChecks=0,lastCopySequence=0;
    SurfaceCopyResult lastCopy;
    std::size_t liveSurfaces=0,livePixels=0,livePalettes=0;
    std::uint64_t residentWorldImports=0,cpuMaterializations=0;
    // Opt-in prepared-frame CPU elapsed time, including driver waits.
    std::array<CommandCpuTiming,4> preparationTiming{}; // record, reset, seal, import
    CommandCpuTiming firstWorldSeal;
    std::uint64_t supersededBeforeSeal=0,inheritedUiImports=0,inheritedSourcePresentations=0;
    RenderStats stats;
    Driver driver;
};
enum class CommandDiagnostics {Skip,Verify};
enum class CommandConsumerState {Active,Ended,Aborted,Failed};
struct CommandConsumerOptions {
    CommandDiagnostics diagnostics=CommandDiagnostics::Skip;
    // Explicit offline export mode; ordinary GPU execution never reads PRESENT.
    bool exportImages=false;
    CommandStreamMode stream=CommandStreamMode::Bounded;
    std::function<GpuFrame(std::uint64_t,std::uint64_t)> residentWorld={};
    bool prepareResidentFrames=false;
    bool reuseSealedUi=false;
    std::function<void(const SurfaceCommand&,const Image&)> cpuRead={};
    std::uint32_t cpuReadSession=0;
    std::shared_ptr<CommandCopyDiagnostics> copyDiagnostics={};
};
// GUI-thread session. Renderer must outlive consumer; GPU leases may outlive both.
// Batches commit command by command, never transactionally. An execution or
// admission failure terminates the session and releases only its owned surfaces.
// CHECK records are structurally validated even when comparison is disabled.
class CommandConsumer final {
public:
    CommandConsumer(GlBlitter& renderer,std::function<void(GpuFrame)> present,
                    CommandConsumerOptions options={});
    ~CommandConsumer();
    CommandConsumer(const CommandConsumer&)=delete;
    CommandConsumer& operator=(const CommandConsumer&)=delete;
    void submit(const SurfaceCommand& command);
    void submit(const SurfaceCommand* commands,std::size_t count);
    // Signal producer completion. Requires an accepted END; missing END fails.
    void finish();
    void abort();
    CommandConsumerState state() const;
    const CommandResult& result() const;
    std::uint64_t preparedGeneration() const;
    void presentPrepared(const GpuFrame&,std::uint64_t generation);
    std::uint64_t sealedGeneration() const;
    QSize sealedWorldSize() const;
    CommandDisplayState displayState() const;
    bool presentImportedSealed();
    void presentSealed(const GpuFrame&,std::uint64_t generation);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
CommandResult replayCommands(const std::vector<SurfaceCommand>& commands);
// Decoded, complete bounded replay. PRESENT sends a GPU lease; CHECK operations
// retain their explicit diagnostic readbacks. Callback runs on the GUI thread.
CommandResult replayCommandsGpu(const std::vector<SurfaceCommand>& commands,
                               GlBlitter& renderer,const std::function<void(GpuFrame)>& present);
}
