#include "engine.hpp"

#include <chrono>
#include <ctime>

#include "i18n.hpp"

namespace sb::pc {
namespace {

using Clock = std::chrono::steady_clock;

std::string clockText() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char buf[16];
    std::strftime(buf, sizeof(buf), "%H:%M:%S", &local);
    return buf;
}

}  // namespace

// ---------------------------------------------------------------- JobContext

bool JobContext::call(proto::Op op, const std::vector<std::string>& args, proto::Response& out, std::string& err) {
    if (!conn_) {
        err = tr("Switch not connected");
        return false;
    }
    proto::Request req;
    req.op = op;
    req.args = args;
    if (!proto::sendRequest(*conn_, req) || !proto::recvResponse(*conn_, out)) {
        lost_ = true;
        err = tr("Connection to the Switch lost");
        return false;
    }
    return true;
}

Progress JobContext::progress(const std::string& label) {
    Engine* engine = &engine_;
    return [engine, label](uint64_t done, uint64_t total) { engine->setProgress(label, done, total); };
}

void JobContext::ui(UiTask task) {
    std::lock_guard<std::mutex> lock(engine_.mutex_);
    engine_.uiTasks_.push_back(std::move(task));
}

void JobContext::log(const std::string& text) { engine_.log(text); }

// ---------------------------------------------------------------- Engine

bool Engine::start(const std::string& bindIp, const proto::Ports& ports, const std::string& name, std::string& err) {
    bindIp_ = bindIp;
    ports_ = ports;
    setPcName(name);
    if (!server_.listen(bindIp, ports.tcp, err)) return false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        status_.listening = true;
    }
    stop_ = false;
    network_ = std::thread([this] { networkLoop(); });
    discovery_ = std::thread([this] {
        const i18n::ConsoleScope scope(consoleName_);
        std::string discoveryErr;
        const bool ok = net::runDiscoveryResponder(
            bindIp_, ports_.discovery, proto::kDiscoveryRequest,
            [this] { return std::string(proto::kDiscoveryReplyPrefix) + pcName(); }, stop_, discoveryErr);
        if (!ok) log(trf("Automatic search unavailable ({0}): enter the PC's IP address on the Switch", discoveryErr));
    });
    return true;
}

void Engine::stop() {
    if (!network_.joinable() && !discovery_.joinable()) return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
        queue_.clear();
        // Un transfert en cours est interrompu : la destination n'est remplacée
        // qu'une fois tout reçu et vérifié, elle reste donc intacte.
        if (status_.busy && conn_) conn_->abort();
    }
    cv_.notify_all();
    if (network_.joinable()) network_.join();
    if (discovery_.joinable()) discovery_.join();
    server_.close();
}

void Engine::setPcName(const std::string& name) {
    std::lock_guard<std::mutex> lock(mutex_);
    pcName_ = name;
}

std::string Engine::pcName() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return pcName_;
}

void Engine::post(const std::string& label, Job job) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        queue_.push_back(Item{label, std::move(job)});
        status_.queued = queue_.size();
    }
    cv_.notify_all();
}

void Engine::kick(const std::string& switchId) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (status_.peerId != switchId) return;
        kickId_ = switchId;
    }
    cv_.notify_all();
}

void Engine::cancelQueued() {
    std::lock_guard<std::mutex> lock(mutex_);
    queue_.clear();
    status_.queued = 0;
}

EngineStatus Engine::status() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_;
}

void Engine::runUiTasks() {
    std::vector<UiTask> tasks;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        tasks.swap(uiTasks_);
    }
    for (auto& task : tasks) task();
}

std::vector<std::string> Engine::takeLog() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> out;
    out.swap(log_);
    return out;
}

void Engine::log(const std::string& text) {
    std::lock_guard<std::mutex> lock(mutex_);
    log_.push_back("[" + clockText() + "] " + text);
}

void Engine::setProgress(const std::string& label, uint64_t done, uint64_t total) {
    std::lock_guard<std::mutex> lock(mutex_);
    status_.activity = label;
    status_.done = done;
    status_.total = total;
}

void Engine::acceptOne() {
    std::string err;
    auto candidate = server_.accept(err, 200);
    if (!candidate) {
        if (!err.empty() && !stop_) {
            if (err != lastRefusal_) log(err);
            lastRefusal_ = err;
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
        return;
    }
    const std::string ip = candidate->peerAddress();
    const secure::Identity me{security_.pcId, pcName()};
    secure::ClientHello hello;
    auto refused = [&](const std::string& why) {
        // Une même Switch réessaie souvent : on ne répète pas le même message.
        const std::string text = trf("Connection refused from {0}: {1}", ip, why);
        if (text != lastRefusal_) log(text);
        lastRefusal_ = text;
    };
    if (!secure::readClientHello(*candidate, me, hello, err)) return refused(err);
    if (hello.kind != secure::Kind::Session) {
        secure::refuse(*candidate, me, secure::Status::Refused, tr("pairing request sent to the wrong place"));
        return refused(tr("pairing request sent to the wrong place"));
    }
    crypto::Key key{};
    if (me.id.empty() || !security_.keyFor || !security_.keyFor(hello.client.id, key)) {
        secure::refuse(*candidate, me, secure::Status::NotPaired, tr("this Switch is not paired with this PC"));
        return refused(trf("\"{0}\" is not paired (pairing requested on the Switch)", hello.client.name));
    }
    const bool ok = secure::acceptSession(*candidate, hello, me, key, err);
    crypto::wipe(key.data(), key.size());
    if (!ok) return refused(err);
    lastRefusal_.clear();
    const std::string peer = hello.client.name;
    if (security_.seen) security_.seen(hello.client.id, peer);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        conn_ = std::move(candidate);
        status_.connected = true;
        status_.peerName = peer;
        status_.peerIp = ip;
        status_.peerId = hello.client.id;
        kickId_.clear();
        ++status_.connectionId;
    }
    log(trf("Switch connected: {0} ({1})", peer, ip));
}

void Engine::dropConnection(const std::string& why) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        conn_.reset();
        status_.connected = false;
        status_.peerName.clear();
        status_.peerIp.clear();
        status_.peerId.clear();
    }
    if (!why.empty()) log(why);
}

void Engine::networkLoop() {
    const i18n::ConsoleScope scope(consoleName_);
    auto lastExchange = Clock::now();
    while (!stop_) {
        if (!conn_) {
            acceptOne();
            lastExchange = Clock::now();
        }

        bool haveItem = false;
        Item item;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            if (conn_) cv_.wait_for(lock, std::chrono::milliseconds(200), [this] { return stop_ || !queue_.empty(); });
            if (!stop_ && !queue_.empty()) {
                item = std::move(queue_.front());
                queue_.pop_front();
                haveItem = true;
                status_.queued = queue_.size();
                status_.busy = true;
                status_.activity = item.label;
                status_.done = status_.total = 0;
            }
        }

        if (haveItem) {
            JobContext ctx(*this, conn_.get());
            try {
                item.job(ctx);
            } catch (const std::exception& e) {
                log(trf("Internal error: {0}", e.what()));
            }
            {
                std::lock_guard<std::mutex> lock(mutex_);
                status_.busy = false;
                status_.activity.clear();
                status_.done = status_.total = 0;
            }
            if (ctx.lost() && conn_) dropConnection(tr("Connection to the Switch lost"));
            lastExchange = Clock::now();
            continue;
        }

        if (!conn_ || stop_) continue;
        bool kicked = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            kicked = !kickId_.empty() && kickId_ == status_.peerId;
            kickId_.clear();
        }
        if (kicked) {
            dropConnection(tr("Switch unpaired from the PC"));
            continue;
        }
        if (conn_->waitReadable(0)) {
            // La Switch n'envoie jamais rien d'elle-même : c'est une déconnexion.
            dropConnection(tr("Switch disconnected"));
            continue;
        }
        if (Clock::now() - lastExchange > std::chrono::seconds(2)) {
            proto::Request ping;
            proto::Response pong;
            if (!proto::sendRequest(*conn_, ping) || !conn_->waitReadable(8000) || !proto::recvResponse(*conn_, pong)) {
                dropConnection(tr("The Switch is not responding"));
            }
            lastExchange = Clock::now();
        }
    }

    if (conn_) {
        proto::Request bye;
        bye.op = proto::Op::Bye;
        proto::Response r;
        if (proto::sendRequest(*conn_, bye) && conn_->waitReadable(1000)) proto::recvResponse(*conn_, r);
        dropConnection("");
    }
}

}  // namespace sb::pc

namespace sb::pc {

bool JobContext::callBlob(proto::Op op, const std::vector<std::string>& args, proto::Response& out, std::string& blob,
                          std::string& err) {
    blob.clear();
    if (!call(op, args, out, err)) return false;
    if (!out.ok()) return true;
    if (!proto::recvBlob(*conn_, blob)) {
        lost_ = true;
        err = tr("Connection to the Switch lost");
        return false;
    }
    return true;
}

}  // namespace sb::pc
