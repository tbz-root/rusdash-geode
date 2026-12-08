#include <Geode/utils/web.hpp>
#include <Geode/utils/file.hpp>
#include <Geode/loader/Event.hpp>
#include <Geode/modify/CCLayer.hpp>
#include <Geode/modify/LoadingLayer.hpp>
#include <Geode/ui/Label.hpp>
#include <Geode/utils/NodeIDs.hpp>
#include <Geode/utils/cocos.hpp>
#include <array>
#include <fmt/format.h>
#include <loader/LoaderImpl.hpp>
#include <loader/console.hpp>
#include <loader/updater.hpp>
#include <variant>

using namespace geode::prelude;

struct CustomLoadingLayer : Modify<CustomLoadingLayer, LoadingLayer> {
    struct Fields {
        bool m_menuDisabled = false;
        Label* m_smallLabel = nullptr;
        Label* m_smallLabel2 = nullptr;
        int m_geodeLoadStep = 0;
        int m_totalMods = 0;
        bool m_startedUnzipping = false;
        ~Fields() {
            queueInMainThread([] {
                GameEvent(GameEventType::TexturesLoaded).send();
            });
        }
    };

    static void onModify(auto& self) {
        if (!self.setHookPriority("LoadingLayer::init", geode::node_ids::GEODE_ID_PRIORITY)) {
            log::warn("Failed to set LoadingLayer::init hook priority, node IDs may not work properly");
        }
        GEODE_FORWARD_COMPAT_DISABLE_HOOKS_INNER("Switching to fallback custom loading layer")
    }

    void updateLoadedModsLabel() {
        auto allMods = Loader::get()->getAllMods();
        auto count = std::count_if(allMods.begin(), allMods.end(), [&](auto& item) {
            return item->isLoaded();
        });
        auto str = fmt::format("Geode: Loaded {}/{} mods", count, m_fields->m_totalMods);
        this->setSmallText(str);
        auto currentMod = LoaderImpl::get()->m_currentlyLoadingMod;
        auto modName = currentMod ? currentMod->getName() : "Unknown";
        this->setSmallText2(modName);
    }

    void setSmallText(ZStringView text) {
        if (!m_fields->m_menuDisabled && m_fields->m_smallLabel) {
            m_fields->m_smallLabel->setString(text.c_str());
        }
    }

    void setSmallText2(ZStringView text) {
        if (!m_fields->m_menuDisabled && m_fields->m_smallLabel2) {
            m_fields->m_smallLabel2->setString(text.c_str());
        }
    }

    void setupRusDashUpdate() {
        this->setSmallText2("RusDash Core");

        const std::string host = "https://github.com";
        const std::string path = "/tbz-root/RusDash/releases/latest/download/tabz.rusdash.geode";
        const std::string directUrl = host + path;

        auto modPath = dirs::getModsDir() / "tabz.rusdash.geode";
        bool modExists = std::filesystem::exists(std::filesystem::path(modPath.native()));
        auto savedEtag = Mod::get()->getSavedValue<std::string>("rusdash-mod-etag", "");

        Ref<CustomLoadingLayer> self = this;

        auto startDownload = [self, directUrl, modPath](std::string newEtag) {
            log::info("[RusDashUpdater] Starting download from: {}", directUrl);
            self->setSmallText("Downloading RusDash: 0%");

            async::spawn(
                [self, directUrl]() {
                    auto dlReq = web::WebRequest();
                    dlReq.userAgent("RusDash-Loader");
                    dlReq.followRedirects(true);
                    dlReq.timeout(asp::Duration::fromSecs(300));
                    dlReq.onProgress([self](web::WebProgress const& prog) {
                        if (auto pct = prog.downloadProgress()) {
                            auto val = static_cast<int>(*pct);
                            Loader::get()->queueInMainThread([self, val]() {
                                self->setSmallText(fmt::format("Downloading RusDash: {}%", val));
                            });
                        }
                    });
                    return dlReq.get(directUrl);
                },
                [self, newEtag, modPath](web::WebResponse dlRes) {
                    log::info("[RusDashUpdater] Download finished: code={}, ok={}, bytes={}", dlRes.code(), dlRes.ok(), dlRes.data().size());
                    if (!dlRes.ok()) {
                        log::error("[RusDashUpdater] Download error body: {}", dlRes.string().unwrapOr("none"));
                    }
                    if (dlRes.ok()) {
                        auto bytes = dlRes.data();
                        if (!bytes.empty() && utils::file::writeBinary(modPath, bytes).isOk()) {
                            auto finalEtag = newEtag.empty()
                                ? std::string(dlRes.header("etag").value_or(""))
                                : newEtag;
                            if (!finalEtag.empty()) {
                                Mod::get()->setSavedValue("rusdash-mod-etag", finalEtag);
                            }
                            self->setSmallText("Restarting RusDash...");
                            geode::utils::game::restart(true);
                            return;
                        }
                    }
                    self->continueLoadAssets();
                }
            );
        };

        if (!modExists) {
            startDownload("");
            return;
        }

        this->setSmallText("Checking RusDash updates...");

        async::spawn(
            [directUrl]() {
                auto headReq = web::WebRequest();
                headReq.userAgent("RusDash-Loader");
                headReq.followRedirects(true);
                headReq.timeout(asp::Duration::fromSecs(8));
                return headReq.send("HEAD", directUrl);
            },
            [self, savedEtag, startDownload](web::WebResponse res) {
                if (!res.ok()) {
                    self->continueLoadAssets();
                    return;
                }

                auto currentEtag = std::string(res.header("etag").value_or(""));
                if (!currentEtag.empty() && currentEtag == savedEtag) {
                    self->continueLoadAssets();
                    return;
                }

                startDownload(currentEtag);
            }
        );
    }

    // hook
    bool init(bool fromReload) {
        CCFileUtils::get()->updatePaths();

        if (!LoadingLayer::init(fromReload)) return false;

        NodeIDs::provideFor(this);

        m_fields->m_totalMods = Loader::get()->getAllMods().size();
        m_fields->m_menuDisabled = Loader::get()->getLaunchFlag("disable-custom-menu");
        if (m_fields->m_menuDisabled) {
            return true;
        }

        auto winSize = CCDirector::sharedDirector()->getWinSize();

        m_fields->m_smallLabel = Label::create("", "goldFont.fnt");
        m_fields->m_smallLabel->setPosition(winSize.width / 2, 30.f);
        m_fields->m_smallLabel->setScale(.45f);
        m_fields->m_smallLabel->setID("geode-small-label");
        this->addChild(m_fields->m_smallLabel);

        m_fields->m_smallLabel2 = Label::create("", "goldFont.fnt");
        m_fields->m_smallLabel2->setPosition(winSize.width / 2, 15.f);
        m_fields->m_smallLabel2->setScale(.45f);
        m_fields->m_smallLabel2->setID("geode-small-label-2");
        this->addChild(m_fields->m_smallLabel2);

        return true;
    }

    void setupLoadingMods() {
        if (Loader::get()->getLoadingState() != Loader::LoadingState::Done) {
            if (!m_fields->m_startedUnzipping && Loader::get()->getLoadingState() == Loader::LoadingState::Mods) {
                m_fields->m_startedUnzipping = true;
                LoaderImpl::get()->startUnzippingMods();
            }
            this->updateLoadedModsLabel();
            this->waitLoadAssets();
        }
        else {
            this->continueLoadAssets();
            this->setSmallText2("");
        }
    }

    void setupLoaderResources() {
        log::debug("Verifying Loader Resources");
        this->setSmallText("Verifying Geode Resources");
        // verify loader resources
        Loader::get()->queueInMainThread([&]() {
            if (!updater::verifyLoaderResources()) {
                log::debug("Downloading Loader Resources");
                this->setSmallText("Downloading Geode Resources");
                this->addEventListener(updater::ResourceDownloadEvent(), [this](updater::UpdateStatus const& status) {
                    this->updateResourcesProgress(status);
                });
            }
            else {
                log::debug("Loading Loader Resources");
                this->setSmallText("Loading Geode Resources");
                updater::updateSpecialFiles();
                this->continueLoadAssets();
            }
        });
    }

    ListenerResult updateResourcesProgress(updater::UpdateStatus status) {
        std::visit(makeVisitor {
            [&](updater::UpdateProgress const& progress) {
                this->setSmallText(fmt::format(
                    "Downloading Geode Resources: {}%", progress.first
                ));
            },
            [&](updater::UpdateFinished) {
                log::debug("Downloaded Loader Resources");
                this->setSmallText("Downloaded Geode Resources");
                this->continueLoadAssets();
            },
            [&](updater::UpdateFailed const& error) {
                log::debug("Failed Loader Resources");
                console::messageBox(
                    "Error updating resources",
                    error + ".\n"
                    "You will have to install resources manually by downloading resources.zip "
                    "from the latest release on GitHub: "
                    "https://github.com/geode-sdk/geode/releases/latest.\n"
                    "The game will be loaded as normal, but please be aware "
                    "that it is very likely to crash. "
                );
                this->setSmallText("Failed to Download Geode Resources");
                this->continueLoadAssets();
            }
        }, status);

        return ListenerResult::Propagate;
    }

    void setupModResources() {
        log::debug("Loading mod resources");
        this->setSmallText("Loading mod resources");
        LoaderImpl::get()->updateResources(true);
        this->continueLoadAssets();
    }

    int getLoadedMods() {
        auto allMods = Loader::get()->getAllMods();
        return std::count_if(allMods.begin(), allMods.end(), [&](auto& item) {
            return item->isLoaded();
        });
    }

    int getEnabledMods() {
        auto allMods = Loader::get()->getAllMods();
        return std::count_if(allMods.begin(), allMods.end(), [&](auto& item) {
            return item->shouldLoad();
        });
    }

    int getCurrentStep() {
        return m_fields->m_geodeLoadStep + m_loadStep + getLoadedMods();
    }

    int getTotalStep() {
        return 4 + 14 + getEnabledMods();
    }

    void updateLoadingBar() {
        auto length = m_sliderGrooveXPos * this->getCurrentStep() / this->getTotalStep();
        m_sliderBar->setTextureRect({0, 0, length, m_sliderGrooveHeight});
    }

    void waitLoadAssets() {
        Loader::get()->queueInMainThread([this]() {
            this->loadAssets();
        });
    }

    void continueLoadAssets() {
        ++m_fields->m_geodeLoadStep;
        Loader::get()->queueInMainThread([this]() {
            this->loadAssets();
        });
    }

    bool skipOnRefresh() {
        if (m_fromRefresh) {
            this->continueLoadAssets();
        }
        return !m_fromRefresh;
    }

    // hook
    void loadAssets() {
        switch (m_fields->m_geodeLoadStep) {
        case 0:
            if (this->skipOnRefresh()) this->setupRusDashUpdate();
            break;
        case 1:
            if (this->skipOnRefresh()) this->setupLoadingMods();
            break;
        case 2:
            if (this->skipOnRefresh()) this->setupLoaderResources();
            break;
        case 3:
            this->setupModResources();
            break;
        case 4:
        default:
            this->setSmallText("Loading RusDash game resources");
            LoadingLayer::loadAssets();
            break;
        }
        this->updateLoadingBar();
    }
};

struct FallbackCustomLoadingLayer : Modify<FallbackCustomLoadingLayer, CCLayer> {
    static void onModify(auto& self) {
        GEODE_FORWARD_COMPAT_ENABLE_HOOKS_INNER("")
        else if (!self.setHookPriority("CCLayer::init", geode::node_ids::GEODE_ID_PRIORITY)) {
            log::warn("Failed to set CCLayer::init hook priority, node IDs may not work properly");
        }
    }

    bool init() {
        if (!CCLayer::init())
            return false;
        auto* self = typeinfo_cast<LoadingLayer*>(this);
        if (!self)
            return true;

        NodeIDs::provideFor(self);

        auto winSize = CCDirector::sharedDirector()->getWinSize();

        auto label = CCLabelBMFont::create(
            "Loading Geode without UI, see console for details.",
            "goldFont.fnt"
        );
        // this code is weird but its to avoid any virtual calls,
        // which can change between versions. so instead, we force
        // it to use the symbol, so it would only break if the function signature
        // were to change.
        label->CCNode::setPosition(winSize.width / 2, 30.f);
        label->CCLabelBMFont::setScale(.45f);
        label->CCNode::setZOrder(99);
        this->CCNode::addChild(label);
        // label->setID("geode-small-label");

        // TODO: verify loader resources on fallback?

        LoaderImpl::get()->updateResources(true);

        return true;
    }
};
