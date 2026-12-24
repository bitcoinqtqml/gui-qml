// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/nodesession.h>

#include <qml/models/preferencesstore.h>

#include <interfaces/handler.h>
#include <interfaces/node.h>
#include <univalue.h>

#include <utility>

NodeSession::NodeSession(execution::Executor& pool, interfaces::Node& node)
    : m_pool(pool),
      m_node(node),
      m_node_strand(pool),
      m_stop_strand(pool),
      m_handlers(std::make_shared<std::vector<std::unique_ptr<interfaces::Handler>>>())
{
}

NodeSession::~NodeSession()
{
    close();
}

bool NodeSession::postNode(std::function<void(interfaces::Node&)> work)
{
    if (!work) return false;
    return m_node_strand.post([node = &m_node, work = std::move(work)] { work(*node); });
}

bool NodeSession::postOn(execution::Strand& strand, std::function<void(interfaces::Node&)> work)
{
    if (!work) return false;
    return strand.post([node = &m_node, work = std::move(work)] { work(*node); });
}

bool NodeSession::postWithPreferences(PreferencesStore& preferences,
                                      std::function<void(interfaces::Node&, QSettings&)> work)
{
    if (!work) return false;
    return preferences.post([node = &m_node, work = std::move(work)](QSettings& settings) {
        work(*node, settings);
    });
}

bool NodeSession::requestRpcStop()
{
    return m_stop_strand.post([node = &m_node] {
        try {
            node->executeRpc("stop", UniValue{UniValue::VARR}, "");
        } catch (...) {
            // Preserve the console's best-effort behavior during shutdown.
        }
    });
}

void NodeSession::registerHandler(std::function<std::unique_ptr<interfaces::Handler>(interfaces::Node&)> factory)
{
    if (!factory) return;
    m_node_strand.post([node = &m_node, handlers = m_handlers, factory = std::move(factory)] {
        if (auto handler = factory(*node)) {
            handlers->push_back(std::move(handler));
        }
    });
}

void NodeSession::close(std::function<void()> on_closed)
{
    if (!m_closing) {
        m_closing = true;
        m_node_strand.post([handlers = m_handlers] { handlers->clear(); });
        m_stop_strand.close();
        m_node_strand.close();
    }
    if (on_closed) {
        auto remaining = std::make_shared<std::atomic<int>>(2);
        auto drained = [remaining, done = std::move(on_closed)] {
            if (remaining->fetch_sub(1) == 1) done();
        };
        m_node_strand.whenDrained(drained);
        m_stop_strand.whenDrained(std::move(drained));
    }
}
