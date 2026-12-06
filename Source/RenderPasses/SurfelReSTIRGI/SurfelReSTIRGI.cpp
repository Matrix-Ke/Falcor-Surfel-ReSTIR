#include "Falcor.h"
#include "RenderGraph/RenderPass.h"
#include "RenderGraph/RenderPassStandardFlags.h"
#include "Utils/Scripting/ScriptBindings.h"
#include "Utils/Math/AABB.h"
#include "Utils/Sampling/SampleGenerator.h"

#include <algorithm>
#include <array>
#include <cmath>

using namespace Falcor;

namespace
{
constexpr uint32_t kCapacity = 100000;
constexpr uint32_t kGridWidth = 64;
constexpr uint32_t kGridLayers = 16;
constexpr uint32_t kGridCellCount = kGridWidth * kGridWidth * (kGridWidth + 6 * kGridLayers);
constexpr uint32_t kReferencesPerSurfel = 256;
constexpr uint32_t kDirectionCount = 16;
constexpr uint32_t kMaxRayBudget = 500000;
constexpr uint32_t kCoverageTile = 16;
constexpr std::array kOutputs = {
    "direct", "indirect", "color", "surfelOnly", "surfelDiscs",
    "surfaceAlbedo", "surfaceNormal", "surfaceDepth", "candidateIndirect", "candidateStatus", "temporalIndirect", "historySamples"
};
constexpr std::array kStats = {
    "Candidate rays", "Reconnection rays", "Surfel update rays", "Cache queries", "Cache hits", "Direct shadow rays",
    "Occluded reconnections", "Rejected reprojections"
};

class SurfelReSTIRGI : public RenderPass
{
public:
    FALCOR_PLUGIN_CLASS(SurfelReSTIRGI, "SurfelReSTIRGI", "Diffuse ReSTIR GI with a world-space surfel cache.");

    static ref<SurfelReSTIRGI> create(ref<Device> pDevice, const Properties& props)
    {
        return make_ref<SurfelReSTIRGI>(pDevice, props);
    }

    static void registerBindings(pybind11::module& module)
    {
        pybind11::class_<SurfelReSTIRGI, RenderPass, ref<SurfelReSTIRGI>> pass(module, "SurfelReSTIRGI");
        pass.def("getStatistics", &SurfelReSTIRGI::getStatistics);
        pass.def_readwrite("freezeCache", &SurfelReSTIRGI::mFreezeCache);
    }

    SurfelReSTIRGI(ref<Device> pDevice, const Properties& props) : RenderPass(pDevice)
    {
        mUseCache = props.get("useCache", true);
        mFreezeCache = props.get("freezeCache", false);
        mUseTemporal = props.get("useTemporal", true);
        mUseSpatial = props.get("useSpatial", true);
        mCollectStats = props.get("collectStats", false);
        mSurfelRayBudget = std::clamp(props.get("surfelRayBudget", 16384u), 1u, kMaxRayBudget);
        mCellSize = props.get("cellSize", 0.f);
        FALCOR_CHECK(mCellSize >= 0.f && std::isfinite(mCellSize), "cellSize must be finite and nonnegative.");
        FALCOR_CHECK(
            pDevice->isShaderModelSupported(ShaderModel::SM6_5) &&
                pDevice->isFeatureSupported(Device::SupportedFeatures::RaytracingTier1_1),
            "SurfelReSTIRGI requires Shader Model 6.5 and Raytracing Tier 1.1."
        );
        mpSampleGenerator = SampleGenerator::create(pDevice, SAMPLE_GENERATOR_DEFAULT);
    }

    Properties getProperties() const override
    {
        Properties props;
        props["useCache"] = mUseCache;
        props["freezeCache"] = mFreezeCache;
        props["useTemporal"] = mUseTemporal;
        props["useSpatial"] = mUseSpatial;
        props["collectStats"] = mCollectStats;
        props["surfelRayBudget"] = mSurfelRayBudget;
        props["cellSize"] = mCellSize;
        return props;
    }

    RenderPassReflection reflect(const CompileData& compileData) override
    {
        RenderPassReflection reflection;
        reflection.addInput("vbuffer", "Packed visibility buffer").bindFlags(ResourceBindFlags::ShaderResource);
        reflection.addInput("viewW", "World-space view direction").bindFlags(ResourceBindFlags::ShaderResource);
        reflection.addInput("mvec", "Motion from current to previous UV").bindFlags(ResourceBindFlags::ShaderResource);
        for (const auto& name : kOutputs)
        {
            reflection.addOutput(name, "Radiance or diagnostic view")
                .texture2D(compileData.defaultTexDims.x, compileData.defaultTexDims.y)
                .format(ResourceFormat::RGBA32Float)
                .bindFlags(ResourceBindFlags::UnorderedAccess | ResourceBindFlags::ShaderResource);
        }
        return reflection;
    }

    void setScene(RenderContext*, const ref<Scene>& pScene) override
    {
        mpScene = pScene;
        invalidatePrograms();
    }

    void renderUI(Gui::Widgets& widget) override
    {
        if (widget.checkbox("Surfel cache", mUseCache))
        {
            mResetCache = true;
            mOptionsChanged = true;
        }
        widget.checkbox("Freeze surfel cache", mFreezeCache);
        mOptionsChanged |= widget.checkbox("Temporal reuse", mUseTemporal);
        mOptionsChanged |= widget.checkbox("Spatial reuse", mUseSpatial);
        mOptionsChanged |= widget.var("Surfel ray budget", mSurfelRayBudget, 1u, kMaxRayBudget);
        if (widget.button("Reset cache and history"))
        {
            mResetCache = true;
            mOptionsChanged = true;
        }
        widget.checkbox("Collect ray and cache statistics", mCollectStats);
        if (mCollectStats)
        {
            widget.tooltip("Reads counters back synchronously. Disable this for GPU timing.");
            for (size_t i = 0; i < kStats.size(); ++i)
                widget.text(fmt::format("{}: {}", kStats[i], mStats[i]));
            if (mStats[3] != 0)
                widget.text(fmt::format("Cache hit rate: {:.1f}%", 100.0 * mStats[4] / mStats[3]));
            widget.text(fmt::format("Internal buffers: {:.1f} MiB", mBufferBytes / (1024.0 * 1024.0)));
        }
    }

    void execute(RenderContext* pContext, const RenderData& renderData) override
    {
        if (!mpScene)
        {
            for (const auto& name : kOutputs)
                if (auto texture = renderData.getTexture(name))
                    pContext->clearUAV(texture->getUAV().get(), float4(0.f, 0.f, 0.f, 1.f));
            return;
        }

        const auto& vbuffer = renderData.getTexture("vbuffer");
        const uint2 dim(vbuffer->getWidth(), vbuffer->getHeight());
        const auto checkDimensions = [&](const char* name)
        {
            const auto& texture = renderData.getTexture(name);
            FALCOR_CHECK(!texture || (texture->getWidth() == dim.x && texture->getHeight() == dim.y), "{} must match vbuffer dimensions.", name);
        };
        checkDimensions("viewW");
        checkDimensions("mvec");
        for (const auto& name : kOutputs)
            checkDimensions(name);

        using UpdateFlags = IScene::UpdateFlags;
        const auto updates = mpScene->getUpdates();
        if ((updates & UpdateFlags::RecompileNeeded) != UpdateFlags::None)
            invalidatePrograms();

        const bool geometryMoved = is_set(updates, UpdateFlags::GeometryMoved);
        mAnchorsDirty |= geometryMoved;
        const auto cacheChanges = UpdateFlags::GeometryChanged | UpdateFlags::MeshesChanged |
            UpdateFlags::MaterialsChanged | UpdateFlags::LightsMoved | UpdateFlags::LightIntensityChanged |
            UpdateFlags::LightPropertiesChanged | UpdateFlags::LightCountChanged | UpdateFlags::RenderSettingsChanged;
        if ((updates & cacheChanges) != UpdateFlags::None)
            mResetCache = true;
        if (mResetCache || mOptionsChanged || geometryMoved || is_set(updates, UpdateFlags::CameraSwitched))
            mHistoryValid = false;

        if (mOptionsChanged)
        {
            auto& dictionary = renderData.getDictionary();
            auto flags = dictionary.getValue(kRenderPassRefreshFlags, RenderPassRefreshFlags::None);
            dictionary[kRenderPassRefreshFlags] = flags | RenderPassRefreshFlags::RenderOptionsChanged;
            mOptionsChanged = false;
        }

        if (!mpCandidates)
            createPrograms();
        if (!mpInitial || any(mFrameDim != dim))
            allocateScreenBuffers(dim);

        auto direct = renderData.getTexture("direct");
        auto indirect = renderData.getTexture("indirect");
        auto color = renderData.getTexture("color");
        auto surfelOnly = renderData.getTexture("surfelOnly");
        auto surfelDiscs = renderData.getTexture("surfelDiscs");
        auto albedo = renderData.getTexture("surfaceAlbedo");
        auto normal = renderData.getTexture("surfaceNormal");
        auto depth = renderData.getTexture("surfaceDepth");
        auto candidate = renderData.getTexture("candidateIndirect");
        auto candidateStatus = renderData.getTexture("candidateStatus");
        auto temporal = renderData.getTexture("temporalIndirect");
        auto historySamples = renderData.getTexture("historySamples");
        if (!direct)
        {
            if (!mpDirectScratch)
                mpDirectScratch = mpDevice->createTexture2D(
                    dim.x, dim.y, ResourceFormat::RGBA32Float, 1, 1, nullptr,
                    ResourceBindFlags::ShaderResource | ResourceBindFlags::UnorderedAccess
                );
            direct = mpDirectScratch;
        }

        const uint2 halfDim = (dim + 1u) / 2u;
        const uint2 tileDim = (halfDim + kCoverageTile - 1u) / kCoverageTile;
        const uint32_t next = mPrevious ^ 1;
        const uint32_t nextCache = mPreviousCache ^ 1;
        const bool updateCache = mUseCache && !mFreezeCache;
        const uint32_t publishedCache = updateCache ? nextCache : mPreviousCache;
        const auto& camera = mpScene->getCamera();
        const float3 cameraPosition = camera->getPosition();
        const float3 cameraForward = normalize(camera->getTarget() - cameraPosition);
        const float pixelSpread = camera->getFrameHeight() / std::max(1e-4f, camera->getFocalLength()) / float(dim.y);
        if (mResetCache)
        {
            const auto& bounds = mpScene->getSceneBounds();
            const float sceneDiameter = bounds.valid() ? 2.f * bounds.radius() : 0.f;
            mCacheCellSize = mCellSize > 0.f ? mCellSize : std::max(1e-4f, sceneDiameter / 48.f);
        }
        // Sampling a frozen cache also requires its last published grid origin.
        if (mResetCache || updateCache)
            mGridOrigin = cameraPosition;

        const auto dispatch = [&](const ref<ComputePass>& pass, const char* name, uint3 threads, auto bind)
        {
            FALCOR_PROFILE(pContext, name);
            auto root = pass->getRootVar();
            auto frame = root["PerFrame"];
            frame["gFrameDim"] = dim;
            frame["gTileDim"] = tileDim;
            frame["gFrame"] = mFrame;
            frame["gUpdateBudget"] = mSurfelRayBudget;
            frame["gUpdateStart"] = mUpdateStart;
            frame["gUseCache"] = uint32_t(mUseCache);
            frame["gGeometryMoved"] = uint32_t(mAnchorsDirty);
            frame["gUseEnvLight"] = uint32_t(mpScene->useEnvLight());
            frame["gUseTemporal"] = uint32_t(mUseTemporal);
            frame["gUseSpatial"] = uint32_t(mUseSpatial);
            frame["gHistoryValid"] = uint32_t(mHistoryValid);
            frame["gCollectStats"] = uint32_t(mCollectStats);
            frame["gWriteIndirect"] = uint32_t(bool(indirect));
            frame["gWriteColor"] = uint32_t(bool(color));
            frame["gWriteSurfelOnly"] = uint32_t(bool(surfelOnly));
            frame["gWriteSurfelDiscs"] = uint32_t(bool(surfelDiscs));
            frame["gWriteSurfaceAlbedo"] = uint32_t(bool(albedo));
            frame["gWriteSurfaceNormal"] = uint32_t(bool(normal));
            frame["gWriteSurfaceDepth"] = uint32_t(bool(depth));
            frame["gWriteCandidateIndirect"] = uint32_t(bool(candidate));
            frame["gWriteCandidateStatus"] = uint32_t(bool(candidateStatus));
            frame["gWriteTemporalIndirect"] = uint32_t(bool(temporal));
            frame["gWriteHistorySamples"] = uint32_t(bool(historySamples));
            frame["gUseAnalyticLights"] = uint32_t(mpScene->useAnalyticLights());
            frame["gCellSize"] = mCacheCellSize;
            frame["gGridOrigin"] = mGridOrigin;
            frame["gCameraPosition"] = cameraPosition;
            frame["gCameraForward"] = cameraForward;
            frame["gPixelSpread"] = pixelSpread;
            bind(root);
            pass->execute(pContext, threads);
        };
        const auto bindScene = [&](const ShaderVar& root)
        {
            mpScene->bindShaderDataForRaytracing(pContext, root["gScene"]);
        };
        const auto bindSurfaceInputs = [&](const ShaderVar& root)
        {
            root["gVBuffer"] = vbuffer;
            root["gViewW"] = renderData.getTexture("viewW");
        };

        const auto bindGrid = [&](const ShaderVar& root)
        {
            root["gSurfels"] = mpSurfels;
            root["gCellRanges"] = mpCellRanges;
            root["gCellEntries"] = mpCellEntries;
        };
        const auto bindCache = [&](const ShaderVar& root, uint32_t index)
        {
            bindGrid(root);
            root["gCache"] = mCache[index];
            root["gDirections"] = mDirections[index];
        };
        const auto allocateGrid = [&]
        {
            dispatch(mpAllocateGrid, "Allocate surfel grid ranges", uint3(kGridCellCount, 1, 1), [&](const ShaderVar& root)
            {
                root["gCounters"] = mpCounters;
                root["gCellCounts"] = mpCellCounts;
                root["gCellRangesOut"] = mpCellRanges;
            });
        };

        if (mCollectStats)
            pContext->clearUAV(mpStats->getUAV().get(), uint4(0));
        if (mResetCache)
        {
            dispatch(mpReset, "Reset surfel cache", uint3(kCapacity, 1, 1), [&](const ShaderVar& root)
            {
                root["gSurfelOut"] = mpSurfels;
                root["gCacheOut"] = mCache[mPreviousCache];
                root["gDirectionsOut"] = mDirections[mPreviousCache];
                root["gActivity"] = mpActivity;
            });
            pContext->clearUAV(mpPoolPressure->getUAV().get(), uint4(0));
            mUpdateStart = 0;
            if (!updateCache)
            {
                pContext->clearUAV(mpCounters->getUAV().get(), uint4(0));
                pContext->clearUAV(mpCellCounts->getUAV().get(), uint4(0));
                allocateGrid();
            }
            mResetCache = false;
        }

        if (updateCache)
        {
            pContext->clearUAV(mpCounters->getUAV().get(), uint4(0));
            dispatch(mpMaintain, "Maintain surfel pool", uint3(kCapacity, 1, 1), [&](const ShaderVar& root)
            {
                bindScene(root);
                root["gSurfelOut"] = mpSurfels;
                root["gActivity"] = mpActivity;
                root["gPoolPressure"] = mpPoolPressure;
                root["gCounters"] = mpCounters;
                root["gFreeSlots"] = mpFreeSlots;
                root["gActiveSlots"] = mpActiveSlots;
            });
            pContext->clearUAV(mpCellCounts->getUAV().get(), uint4(0));
            dispatch(mpCountGrid, "Count surfels in intersecting cells", uint3(kCapacity, 1, 1), [&](const ShaderVar& root)
            {
                root["gSurfels"] = mpSurfels;
                root["gCellCounts"] = mpCellCounts;
            });
            allocateGrid();
            pContext->clearUAV(mpCellCounts->getUAV().get(), uint4(0));
            dispatch(mpScatterGrid, "Write cell-to-surfel indices", uint3(kCapacity, 1, 1), [&](const ShaderVar& root)
            {
                root["gSurfels"] = mpSurfels;
                root["gCellCounts"] = mpCellCounts;
                root["gCellRanges"] = mpCellRanges;
                root["gCellEntriesOut"] = mpCellEntries;
            });

            pContext->copyResource(mCache[nextCache].get(), mCache[mPreviousCache].get());
            pContext->copyResource(mDirections[nextCache].get(), mDirections[mPreviousCache].get());
            dispatch(mpUpdate, "Trace and integrate surfel irradiance", uint3(std::min(kCapacity, mSurfelRayBudget * 2), 1, 1), [&](const ShaderVar& root)
            {
                bindScene(root);
                bindCache(root, mPreviousCache);
                mpSampleGenerator->bindShaderData(root);
                root["gStats"] = mpStats;
                root["gCounters"] = mpCounters;
                root["gActiveSlots"] = mpActiveSlots;
                root["gCacheOut"] = mCache[nextCache];
                root["gDirectionsOut"] = mDirections[nextCache];
            });
            dispatch(mpPropose, "Find least-covered pixels", uint3(tileDim * kCoverageTile, 1), [&](const ShaderVar& root)
            {
                bindScene(root);
                bindSurfaceInputs(root);
                bindGrid(root);
                root["gProposals"] = mpProposals;
                root["gActivity"] = mpActivity;
            });
            pContext->clearUAV(mpPoolPressure->getUAV().get(), uint4(0));
            // New surfels join the spatial index on the next update.
            dispatch(mpAllocate, "Allocate surfels", uint3(tileDim.x * tileDim.y, 1, 1), [&](const ShaderVar& root)
            {
                bindScene(root);
                bindSurfaceInputs(root);
                root["gCounters"] = mpCounters;
                root["gFreeSlots"] = mpFreeSlots;
                root["gPoolPressure"] = mpPoolPressure;
                root["gProposals"] = mpProposals;
                root["gSurfelOut"] = mpSurfels;
                root["gCacheOut"] = mCache[nextCache];
                root["gDirectionsOut"] = mDirections[nextCache];
            });
        }

        dispatch(mpCandidates, "Generate GI candidates", uint3(dim, 1), [&](const ShaderVar& root)
        {
            bindScene(root);
            bindSurfaceInputs(root);
            mpSampleGenerator->bindShaderData(root);
            root["gStats"] = mpStats;
            bindCache(root, publishedCache);
            root["gPrimaryOut"] = mPrimary[next];
            root["gReservoirOut"] = mpInitial;
            root["gDirect"] = direct;
            root["gSurfaceAlbedo"] = albedo;
            root["gSurfaceNormal"] = normal;
            root["gSurfaceDepth"] = depth;
            root["gCandidateIndirect"] = candidate;
            root["gCandidateStatus"] = candidateStatus;
        });
        dispatch(mpTemporal, "Temporal GI reuse", uint3(dim, 1), [&](const ShaderVar& root)
        {
            bindScene(root);
            mpSampleGenerator->bindShaderData(root);
            root["gStats"] = mpStats;
            bindCache(root, publishedCache);
            root["gMotion"] = renderData.getTexture("mvec");
            root["gPrimary"] = mPrimary[next];
            root["gPreviousPrimary"] = mPrimary[mPrevious];
            root["gHistory"] = mTemporal[mPrevious];
            root["gInput"] = mpInitial;
            root["gReservoirOut"] = mTemporal[next];
            root["gTemporalIndirect"] = temporal;
            root["gHistorySamples"] = historySamples;
        });
        dispatch(mpShade, "Spatial GI reuse and shade", uint3(dim, 1), [&](const ShaderVar& root)
        {
            bindScene(root);
            mpSampleGenerator->bindShaderData(root);
            root["gStats"] = mpStats;
            root["gPrimary"] = mPrimary[next];
            root["gInput"] = mTemporal[next];
            root["gDirectIn"] = direct;
            root["gIndirect"] = indirect;
            root["gColor"] = color;
            root["gSurfelOnly"] = surfelOnly;
            root["gSurfelDiscs"] = surfelDiscs;
            bindCache(root, publishedCache);
        });

        if (mCollectStats)
            pContext->readBuffer(mpStats.get(), mStats.data(), 0, sizeof(mStats));
        if (updateCache)
        {
            mAnchorsDirty = false;
            mPreviousCache = nextCache;
            mUpdateStart = (mUpdateStart + mSurfelRayBudget * 2) % kCapacity;
        }
        mPrevious = next;
        mHistoryValid = true;
        ++mFrame;
    }

private:
    pybind11::dict getStatistics() const
    {
        pybind11::dict result;
        if (mCollectStats)
        {
            for (size_t i = 0; i < kStats.size(); ++i)
                result[kStats[i]] = mStats[i];
            result["Internal buffer bytes"] = mBufferBytes;
        }
        return result;
    }

    void invalidatePrograms()
    {
        mpCandidates = nullptr;
        mpInitial = nullptr;
        mResetCache = true;
        mHistoryValid = false;
        mFrame = 0;
    }

    void createPrograms()
    {
        const auto create = [&](const char* entry)
        {
            ProgramDesc desc;
            desc.addShaderModules(mpScene->getShaderModules());
            desc.addShaderLibrary("RenderPasses/SurfelReSTIRGI/SurfelReSTIRGI.cs.slang").csEntry(entry);
            desc.addTypeConformances(mpScene->getTypeConformances());
            desc.setShaderModel(ShaderModel::SM6_5);
            DefineList defines = mpScene->getSceneDefines();
            defines.add(mpSampleGenerator->getDefines());
            defines.add("PAD_RANDOM_NUMBERS", "0");
            return ComputePass::create(mpDevice, desc, defines, true);
        };
        mpReset = create("resetCache");
        mpMaintain = create("maintainSurfels");
        mpCountGrid = create("countGrid");
        mpAllocateGrid = create("allocateGrid");
        mpScatterGrid = create("scatterGrid");
        mpPropose = create("findCoverage");
        mpUpdate = create("updateIrradiance");
        mpAllocate = create("allocateSurfels");
        mpCandidates = create("generateCandidates");
        mpTemporal = create("temporalResampling");
        mpShade = create("spatialAndShade");
        mpSurfels = mpDevice->createStructuredBuffer(mpReset->getRootVar()["gSurfelOut"], kCapacity);
        for (auto& cache : mCache)
            cache = mpDevice->createStructuredBuffer(mpReset->getRootVar()["gCacheOut"], kCapacity);
        for (auto& directions : mDirections)
            directions = mpDevice->createStructuredBuffer(mpReset->getRootVar()["gDirectionsOut"], kCapacity * kDirectionCount);
        mpCellRanges = mpDevice->createStructuredBuffer(mpAllocateGrid->getRootVar()["gCellRangesOut"], kGridCellCount);
        mpCellEntries = mpDevice->createStructuredBuffer(mpScatterGrid->getRootVar()["gCellEntriesOut"], kCapacity * kReferencesPerSurfel);
        mpCellCounts = mpDevice->createTypedBuffer<uint32_t>(kGridCellCount);
        mpActivity = mpDevice->createTypedBuffer<uint32_t>(kCapacity);
        mpFreeSlots = mpDevice->createTypedBuffer<uint32_t>(kCapacity);
        mpActiveSlots = mpDevice->createTypedBuffer<uint32_t>(kCapacity);
        mpCounters = mpDevice->createTypedBuffer<uint32_t>(5);
        mpPoolPressure = mpDevice->createTypedBuffer<uint32_t>(1);
        mpStats = mpDevice->createTypedBuffer<uint32_t>(kStats.size());
    }

    void allocateScreenBuffers(uint2 dim)
    {
        auto root = mpCandidates->getRootVar();
        const uint32_t count = dim.x * dim.y;
        mpInitial = mpDevice->createStructuredBuffer(root["gReservoirOut"], count);
        for (auto& buffer : mTemporal)
            buffer = mpDevice->createStructuredBuffer(root["gReservoirOut"], count);
        for (auto& buffer : mPrimary)
            buffer = mpDevice->createStructuredBuffer(root["gPrimaryOut"], count);

        const uint2 tileDim = ((dim + 1u) / 2u + kCoverageTile - 1u) / kCoverageTile;
        mpProposals = mpDevice->createTypedBuffer<uint32_t>(tileDim.x * tileDim.y);
        mBufferBytes = mpInitial->getSize() + mpSurfels->getSize() + mpCellRanges->getSize() + mpCellEntries->getSize() +
            mpCellCounts->getSize() + mpFreeSlots->getSize() + mpActiveSlots->getSize() + mpActivity->getSize() + mpCounters->getSize() +
            mpPoolPressure->getSize() + mpProposals->getSize() + mpStats->getSize();
        for (size_t i = 0; i < 2; ++i)
            mBufferBytes += mTemporal[i]->getSize() + mPrimary[i]->getSize() + mCache[i]->getSize() + mDirections[i]->getSize();
        mFrameDim = dim;
        mpDirectScratch = nullptr;
        mHistoryValid = false;
    }

    ref<Scene> mpScene;
    ref<Texture> mpDirectScratch;
    ref<SampleGenerator> mpSampleGenerator;
    ref<ComputePass> mpReset, mpMaintain, mpCountGrid, mpAllocateGrid, mpScatterGrid;
    ref<ComputePass> mpPropose, mpUpdate, mpAllocate, mpCandidates, mpTemporal, mpShade;
    ref<Buffer> mpSurfels, mpCellRanges, mpCellEntries, mpCellCounts, mpFreeSlots, mpActiveSlots, mpActivity;
    ref<Buffer> mpCounters, mpPoolPressure, mpProposals, mpStats, mpInitial;
    std::array<ref<Buffer>, 2> mCache, mDirections, mTemporal, mPrimary;
    std::array<uint32_t, kStats.size()> mStats{};
    size_t mBufferBytes = 0;
    uint2 mFrameDim = {};
    uint32_t mFrame = 0;
    uint32_t mPrevious = 0;
    uint32_t mPreviousCache = 0;
    uint32_t mUpdateStart = 0;
    uint32_t mSurfelRayBudget = 0;
    float mCellSize = 0.f;
    float mCacheCellSize = 0.f;
    float3 mGridOrigin = {};
    bool mAnchorsDirty = false;
    bool mUseCache = true;
    bool mFreezeCache = false;
    bool mUseTemporal = true;
    bool mUseSpatial = true;
    bool mCollectStats = false;
    bool mOptionsChanged = false;
    bool mHistoryValid = false;
    bool mResetCache = true;
};
} // namespace

extern "C" FALCOR_API_EXPORT void registerPlugin(PluginRegistry& registry)
{
    registry.registerClass<RenderPass, SurfelReSTIRGI>();
    ScriptBindings::registerBinding(SurfelReSTIRGI::registerBindings);
}
