// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the real LLCore queue, worker, handle cache and response callbacks.
#include "linden_common.h"
#include "llerrorcontrol.h"
#include "httprequest.h"
#include "httphandler.h"
#include "httpresponse.h"
#include "httpoptions.h"
#include "httpheaders.h"
#include "bufferarray.h"
#include <chrono>
#include <iostream>
#include <set>
#include <thread>
#include <vector>

using namespace LLCore;
using Service = HttpOptions::Service;
static void check(bool valid, const std::string& reason)
{
    if (!valid)
    {
        std::cerr << "FAIL " << reason << std::endl;
        std::exit(1);
    }
}

struct Reply final : HttpHandler
{
    bool done = false;
    HttpStatus status;
    std::string body;
    void onCompleted(HttpHandle, HttpResponse* response) override
    {
        status = response->getStatus();
        body.resize(response->getBodySize());
        if (!body.empty())
        {
            response->getBody()->read(0, body.data(), body.size());
        }
        done = true;
    }
};

int main(int argc, char** argv)
{
    check(argc == 6, "expected local certificate and four loopback ports");
    // The worker is the only writer. Read the observations after it has joined.
    std::multiset<std::string> observations;
    LLError::setDefaultLevel(LLError::LEVEL_INFO);
    auto recorder = LLError::addGenericRecorder([&](LLError::ELevel, const std::string& line)
    {
        const auto pos = line.find("Direct ");
        if (pos != std::string::npos && line.find(" response used HTTP/", pos) != std::string::npos)
        {
            observations.insert(line.substr(pos));
        }
    });
    check(curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK, "curl init");
    check(HttpRequest::createService(), "HTTP service");
    check(HttpRequest::setStaticPolicyOption(HttpRequest::PO_CA_FILE, HttpRequest::GLOBAL_POLICY_ID,
                                              std::string(argv[1]), nullptr), "test CA");
    const auto normal = HttpRequest::DEFAULT_POLICY_ID;
    const auto deep = HttpRequest::createPolicyClass();
    check(deep != HttpRequest::INVALID_POLICY_ID, "deep policy");
    check(HttpRequest::setStaticPolicyOption(HttpRequest::PO_PIPELINING_DEPTH, deep, 5L, nullptr), "depth");
    check(HttpRequest::startThread(), "HTTP worker");

    const std::string tls = "https://127.0.0.1:";
    const std::string dual = tls + argv[2], fallback = tls + argv[3], second = tls + argv[4];
    const std::string plain = std::string("http://127.0.0.1:") + argv[5];
    {
        HttpRequest request;
        auto wait = [&](const std::shared_ptr<Reply>& reply, const std::string& name)
        {
            auto timeout = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (!reply->done && std::chrono::steady_clock::now() < timeout)
            {
                request.update(0);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            check(reply->done, "timeout " + name);
        };
        auto get = [&](Service service, const std::string& url, const std::string& expected,
                       bool post = false, bool override_host = false, bool verify = true)
        {
            auto options = std::make_shared<HttpOptions>();
            options->setService(service);
            options->setSSLVerifyPeer(verify);
            // Match verification settings across the mixed-protocol requests
            // so that connection reuse is really tested.
            options->setSSLVerifyHost(true);
            options->setRetries(0);
            auto headers = std::make_shared<HttpHeaders>();
            if (override_host) headers->append("Host", "localhost");
            const auto policy = (service == Service::MapTile || service == Service::Mesh) ? deep : normal;
            auto reply = std::make_shared<Reply>();
            HttpHandle id = LLCORE_HTTP_HANDLE_INVALID;
            const bool range = url.ends_with("/range") || url.ends_with("/wrong");
            if (post)
            {
                auto* data = new BufferArray();
                data->append("TEST", 4);
                id = request.requestPost(policy, url, data, options, headers, reply);
                data->release();
            }
            else if (range)
            {
                id = request.requestGetByteRange(policy, url, 4, 4, options, headers, reply);
            }
            else
            {
                id = request.requestGet(policy, url, options, headers, reply);
            }
            check(id != LLCORE_HTTP_HANDLE_INVALID, "enqueue " + url);
            wait(reply, url);
            std::cout << url << " " << reply->status.toTerseString() << " " << reply->body << std::endl;
            if (url.ends_with("/wrong"))
            {
                check(reply->status == HttpStatus(HttpStatus::LLCORE, HE_INV_CONTENT_RANGE_HDR), "wrong offset");
                return;
            }
            check(reply->status.getType() == (range ? 206 : 200) && reply->body == expected, "response " + url);
        };

        // The peer echoes the actual protocol. Plaintext never asks for h2c.
        get(Service::Mesh, plain + "/mesh", "h1");
        get(Service::Mesh, dual + "/range", "h2ok");
        get(Service::Mesh, dual + "/wrong", "");
        get(Service::MapTile, dual + "/map", "h2");
        get(Service::Other, dual + "/texture", "h1");
        get(Service::Mesh, fallback + "/range", "h1ok");
        get(Service::AIS, dual + "/ais", "h2");
        get(Service::LegacyInventory, dual + "/inventory", "h2", true);
        get(Service::LegacyInventory, fallback + "/inventory", "h1", true);
        get(Service::AIS, fallback + "/ais", "h1");
        // AIS uses these verbs as well as GET. Check exactly one delivery
        // of each test body at both types of TLS peer.
        auto writes = [&](const std::string& origin, const std::string& version)
        {
            auto options = std::make_shared<HttpOptions>();
            options->setService(Service::AIS);
            options->setSSLVerifyPeer(true);
            options->setRetries(0);
            auto send = [&](const std::string& verb, auto method, auto... args)
            {
                auto reply = std::make_shared<Reply>();
                auto id = (request.*method)(normal, origin + "/write/" + verb, args..., options, {}, reply);
                check(id != LLCORE_HTTP_HANDLE_INVALID, verb);
                wait(reply, verb);
                check(reply->status.getType() == 200 && reply->body == version, verb + " " + version);
            };
            auto* data = new BufferArray();
            data->append("TEST", 4);
            send("POST", &HttpRequest::requestPost, data);
            send("PUT", &HttpRequest::requestPut, data);
            send("PATCH", &HttpRequest::requestPatch, data);
            data->release();
            send("DELETE", &HttpRequest::requestDelete);
            send("COPY", &HttpRequest::requestCopy);
            std::cout << "AIS writes " << version << " passed" << std::endl;
        };
        writes(dual, "h2");
        writes(fallback, "h1");
        get(Service::GridList, dual + "/grids", "h2");
        get(Service::Simulator, fallback + "/seed", "h1", true);
        get(Service::Simulator, second + "/redirect", "h2");
        get(Service::Other, second + "/cap/unconfirmed", "h1");
        get(Service::Simulator, dual + "/seed", "h2", true);
        get(Service::Other, dual + "/cap/read", "h2");
        get(Service::Other, dual + "/unrelated?path=/cap/read", "h1");
        get(Service::Other, second + "/cap/read", "h1");
        get(Service::Other, plain + "/cap/read", "h1");
        get(Service::Other, dual + "/cap/read", "h1", false, true);
        get(Service::Other, dual + "/cap/read", "h2");
        get(Service::AIS, dual + "/no-peer-check", "h1", false, false, false);

        // Mix pinned, negotiated and fallback requests on both policies.
        // Every completion recycles a handle which may be used for any of them.
        std::vector<std::pair<std::shared_ptr<Reply>, std::string>> pending;
        auto queue = [&](auto policy, Service service, const std::string& origin, const std::string& expected)
        {
            auto options = std::make_shared<HttpOptions>();
            options->setService(service);
            options->setSSLVerifyPeer(true);
            options->setSSLVerifyHost(true);
            options->setRetries(0);
            auto reply = std::make_shared<Reply>();
            check(request.requestGet(policy, origin + "/batch", options, {}, reply) != LLCORE_HTTP_HANDLE_INVALID,
                  "batch enqueue");
            pending.emplace_back(reply, expected);
        };
        for (int i = 0; i < 32; ++i)
        {
            queue(deep, Service::Mesh, dual, "h2");
            queue(normal, Service::Other, dual, "h1");
            queue(deep, Service::Other, dual, "h1");
            queue(normal, Service::AIS, dual, "h2");
            queue(deep, Service::Mesh, fallback, "h1");
            queue(normal, Service::LegacyInventory, fallback, "h1");
            queue(deep, Service::Mesh, plain, "h1");
            queue(normal, Service::Simulator, dual, "h2");
        }
        for (const auto& [reply, expected] : pending)
        {
            wait(reply, "batch");
            check(reply->status.getType() == 200 && reply->body == expected, "batch protocol " + expected);
        }
        std::cout << pending.size() << " mixed transfers passed" << std::endl;

        // Keep a stream open on a warm session while a sibling finishes.
        auto exercise = [&](auto policy, Service service, const std::string& operation)
        {
            auto options = std::make_shared<HttpOptions>();
            options->setService(service);
            options->setSSLVerifyPeer(true);
            options->setRetries(0);
            auto held = std::make_shared<Reply>(), sibling = std::make_shared<Reply>();
            const auto url = dual + "/" + operation;
            auto handle = request.requestGet(policy, url + "/hold", options, {}, held);
            check(handle != LLCORE_HTTP_HANDLE_INVALID, "hold");
            check(request.requestGet(policy, url + "/check", options, {}, sibling) != LLCORE_HTTP_HANDLE_INVALID,
                  "sibling");
            wait(sibling, operation);
            check(sibling->body == "shared" && !held->done, operation + " multiplex " + sibling->body);
            if (operation == "cancel")
            {
                check(request.requestCancel(handle, {}) != LLCORE_HTTP_HANDLE_INVALID, operation);
                wait(held, operation);
                check(held->status == HttpStatus(HttpStatus::LLCORE, HE_OP_CANCELED), operation);
            }
            else
            {
                check(request.requestStopThread({}) != LLCORE_HTTP_HANDLE_INVALID, operation);
            }
            std::cout << operation << " on multiplexed session" << std::endl;
        };
        exercise(deep, Service::Mesh, "cancel");
        get(Service::Mesh, dual + "/range", "h2ok");
        get(Service::Other, dual + "/texture", "h1");
        exercise(normal, Service::AIS, "stop");
    }
    check(HttpRequest::destroyService(), "stop");
    LLError::removeRecorder(recorder);
    std::multiset<std::string> expected;
    for (std::string service : {"map tile", "grid list", "mesh", "AIS inventory", "legacy inventory", "simulator capability"})
    {
        const auto prefix = "Direct " + service + " response used HTTP/";
        expected.insert(prefix + "2");
        if (service != "map tile" && service != "grid list") expected.insert(prefix + "1.1");
    }
    check(observations == expected, "one URL-free observation per service and successful direct version");
    curl_global_cleanup();
    std::cout << "LLCore protocol checks passed" << std::endl;
}
