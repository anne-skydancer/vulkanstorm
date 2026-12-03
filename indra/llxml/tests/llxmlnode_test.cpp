// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
/**
 * @file   llxmlnode_test.cpp
 * @brief  Tests of LLXMLNode, LLXmlTree and LLXmlParser found by the llxml cleanup.
 */

#include "linden_common.h"

#include "../llxmlnode.h"

#include "llsd.h"
#include "stringize.h"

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

    // Every control character XML 1.0 forbids is replaced, 0x14 to 0x1F included; tab, line feed and carriage
    // return stay. The test compared with decimal 20, so 0x14 to 0x1F were written as they were.
    template<> template<>
    void xmlnode_object::test<2>()
    {
        for (int c = 0; c < 0x20; ++c)
        {
            std::string in = "a";
            in.push_back(static_cast<char>(c));
            in.push_back('b');
            const bool kept = c == 0x09 || c == 0x0A || c == 0x0D;
            ensure_equals(STRINGIZE("control character " << c), LLXMLNode::escapeXML(in), kept ? in : std::string("a?b"));
        }
        ensure_equals("markup is escaped", LLXMLNode::escapeXML("<a href=\"x\">&'</a>"),
                      std::string("&lt;a href=&quot;x&quot;&gt;&amp;&apos;&lt;/a&gt;"));
        ensure_equals("UTF-8 passes", LLXMLNode::escapeXML("caf\xC3\xA9"), std::string("caf\xC3\xA9"));
    }
}
