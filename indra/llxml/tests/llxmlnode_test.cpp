// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
/**
 * @file   llxmlnode_test.cpp
 * @brief  Tests of LLXMLNode, LLXmlTree and LLXmlParser found by the llxml cleanup.
 */

#include "linden_common.h"

#include "../llxmlnode.h"

#include "llsd.h"

#include "../test/lltut.h"

#include <string>

namespace
{
LLXMLNodePtr parse(const std::string& xml)
{
    LLXMLNodePtr node;
    if (!LLXMLNode::parseBuffer(xml.data(), xml.size(), node, nullptr))
    {
        return nullptr;
    }
    return node;
}

// The <value> element, read as XML-RPC; false when it is refused.
bool xmlrpc(const std::string& value_xml, LLSD& result)
{
    LLXMLNodePtr node = parse(value_xml);
    tut::ensure("the test's XML parses", node.notNull());
    return node->fromXMLRPCValue(result);
}
}

namespace tut
{
    struct xmlnode_data
    {
    };

    typedef test_group<xmlnode_data> xmlnode_test;
    typedef xmlnode_test::object xmlnode_object;
    xmlnode_test tut_xmlnode("llxmlnode");

    // An XML-RPC number the server got wrong is refused; std::stoi and std::stod threw here.
    template<> template<>
    void xmlnode_object::test<1>()
    {
        LLSD result;
        ensure("an empty <int> is refused", !xmlrpc("<value><int></int></value>", result));
        ensure("an <int> out of range is refused", !xmlrpc("<value><i4>99999999999</i4></value>", result));
        ensure("an <int> that is not a number is refused", !xmlrpc("<value><int>abc</int></value>", result));
        ensure("an empty <boolean> is refused", !xmlrpc("<value><boolean></boolean></value>", result));
        ensure("a <double> that is not a number is refused", !xmlrpc("<value><double>x</double></value>", result));
        ensure("a <double> out of range is refused", !xmlrpc("<value><double>1e999</double></value>", result));

        ensure("an <int> reads", xmlrpc("<value><int>-42</int></value>", result));
        ensure_equals("its value", result.asInteger(), -42);
        ensure("a signed <i4> with trailing text reads as before", xmlrpc("<value><i4>+7 days</i4></value>", result));
        ensure_equals("its value", result.asInteger(), 7);
        ensure("a <boolean> reads", xmlrpc("<value><boolean>1</boolean></value>", result));
        ensure("its value", result.isBoolean() && result.asBoolean());
        ensure("a <double> reads", xmlrpc("<value><double>2.5</double></value>", result));
        ensure_equals("its value", result.asReal(), 2.5);
    }
}
