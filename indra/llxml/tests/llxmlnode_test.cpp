// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
/**
 * @file   llxmlnode_test.cpp
 * @brief  Tests of LLXMLNode, LLXmlTree and LLXmlParser found by the llxml cleanup.
 */

#include "linden_common.h"

#include "../llxmlnode.h"
#include "../llxmlparser.h"
#include "../llxmltree.h"

#include "llsd.h"
#include "stringize.h"

#include "../test/lltut.h"

#include <limits>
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
    // return stay. The old code compared with decimal 20, so 0x14 to 0x1F were written as they were.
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

    // A CDATA section leaves the nesting depth as it found it; its end added one more instead of taking one off.
    template<> template<>
    void xmlnode_object::test<3>()
    {
        LLXmlParser parser;
        const std::string xml = "<a><b><![CDATA[x < y]]></b><![CDATA[z]]></a>";
        ensure("parses", parser.parse(xml.data(), static_cast<int>(xml.size()), true) != 0);
        ensure_equals("depth after the document", parser.getDepth(), 0);
    }

    // LLXmlTreeNode::getTextContents gives the same text every time; it removed the escapes from the node's own
    // contents, so a second call lost one more level of them.
    template<> template<>
    void xmlnode_object::test<4>()
    {
        LLXmlTree tree;
        ensure("parses", tree.parseString("<m>\"a \\\\ b \\\" c\"</m>"));
        LLXmlTreeNode* root = tree.getRoot();
        ensure("has a root", root != nullptr);
        const std::string first = root->getTextContents();
        ensure_equals("escapes read once", first, std::string("a \\ b \" c"));
        ensure_equals("the same the second time", root->getTextContents(), first);
    }

    // The integer readers: -2147483648 is an S32, and a value outside a narrower type is refused instead of wrapped.
    template<> template<>
    void xmlnode_object::test<5>()
    {
        LLXMLNodePtr node = parse("<n min=\"-2147483648\" over=\"2147483648\" s8=\"300\" s8ok=\"-128\" u16=\"70000\" s16=\"-40000\"/>");
        ensure("parses", node.notNull());
        S32 s32 = 0;
        ensure("INT_MIN reads", node->getAttributeS32("min", s32));
        ensure_equals("its value", s32, std::numeric_limits<S32>::min());
        ensure("2^31 is refused", !node->getAttributeS32("over", s32));

        S8 s8 = 1;
        ensure("300 is not an S8", !node->getAttributeS8("s8", s8));
        ensure_equals("the value is untouched", s8, S8(1));
        ensure("-128 is", node->getAttributeS8("s8ok", s8));
        ensure_equals("its value", s8, S8(-128));
        U16 u16 = 1;
        ensure("70000 is not a U16", !node->getAttributeU16("u16", u16));
        S16 s16 = 1;
        ensure("-40000 is not an S16", !node->getAttributeS16("s16", s16));
    }

    // The one-value float setters pass their precision on; they dropped it, so every value got %g.
    template<> template<>
    void xmlnode_object::test<6>()
    {
        LLXMLNodePtr node = new LLXMLNode("v", false);
        node->setFloatValue(3.14159265f, LLXMLNode::ENCODING_DEFAULT, 3);
        ensure_equals("F32 with 3 digits", node->getValue(), std::string("3.14"));
        node->setDoubleValue(2.718281828459045, LLXMLNode::ENCODING_DEFAULT, 12);
        ensure_equals("F64 with 12 digits", node->getValue(), std::string("2.71828182846"));
        node->setFloatValue(0.5f);
        ensure_equals("no precision is %g", node->getValue(), std::string("0.5"));
    }

    // Renaming a node that only its parent refers to, from its child map and its list's first and last links:
    // removeChild dropped the last reference and setName went on writing to the freed node. Only ASan sees that on
    // the old code; a plain build passes.
    template<> template<>
    void xmlnode_object::test<7>()
    {
        LLXMLNodePtr parent = new LLXMLNode("parent", false);
        parent->createChild("child", false);
        LLXMLNode* child = parent->getFirstChild().get(); // only the parent holds references to it now
        child->setName("renamed");
        LLXMLNodePtr found;
        ensure("the child is found by its new name", parent->getChild("renamed", found, false));
        ensure("it is the same node", found.get() == child);
        ensure("not by its old one", !parent->getChild("child", found, false));
    }

    // An attribute name that was never added to the string table is looked up as a null key; the comparator made a
    // null compare less than everything, itself included, which std::map does not allow.
    template<> template<>
    void xmlnode_object::test<8>()
    {
        LLXMLNodePtr node = parse("<n a=\"1\" b=\"2\"/>");
        ensure("parses", node.notNull());
        ensure("a name never seen is not an attribute", !node->hasAttribute("llxmlnode_test_name_never_seen_7f3a"));
        ensure("a known one is", node->hasAttribute("b"));

        // The order itself: the lookup above can pass on the old comparator, which made a null less than itself.
        const CompareAttributes less;
        const LLStringTableEntry* b = gStringTable.addStringEntry("b");
        ensure("a null is not less than itself", !less(nullptr, nullptr));
        ensure("a null sorts first", less(nullptr, b) && !less(b, nullptr));
        ensure("a name is not less than itself", !less(b, b));
    }

    // Floats written and read in hex keep their bits, infinities read in decimal; both were read and written
    // through pointers of another type.
    template<> template<>
    void xmlnode_object::test<9>()
    {
        LLXMLNodePtr node = new LLXMLNode("v", false);
        const F32 floats[2] = { 1.5f, -0.25f };
        node->setFloatValue(2, floats, LLXMLNode::ENCODING_HEX);
        ensure_equals("F32 bits", node->getValue(), std::string("3FC00000BE800000"));
        F32 floats_read[2] = {};
        ensure_equals("both read", node->getFloatValue(2, floats_read), 2U);
        ensure("same values", floats_read[0] == floats[0] && floats_read[1] == floats[1]);

        const F64 doubles[1] = { -2.0 };
        node->setDoubleValue(1, doubles, LLXMLNode::ENCODING_HEX);
        ensure_equals("F64 bits", node->getValue(), std::string("C000000000000000"));
        F64 double_read = 0.0;
        ensure_equals("read", node->getDoubleValue(1, &double_read), 1U);
        ensure_equals("same value", double_read, -2.0);

        LLXMLNodePtr inf = parse("<v>inf -inf</v>");
        ensure("parses", inf.notNull());
        F64 infinities[2] = {};
        ensure_equals("both read", inf->getDoubleValue(2, infinities), 2U);
        ensure("+inf", infinities[0] == std::numeric_limits<F64>::infinity());
        ensure("-inf", infinities[1] == -std::numeric_limits<F64>::infinity());
    }

    // Text that expat delivers in pieces (here around an entity) is appended in place; a value read as one piece
    // still has its escapes removed. The tree keeps its attribute values in the map.
    template<> template<>
    void xmlnode_object::test<10>()
    {
        LLXMLNodePtr node = parse("<v>a &amp; b &lt; c</v>");
        ensure("parses", node.notNull());
        ensure_equals("the pieces in order", node->getValue(), std::string("a & b < c"));
        ensure("a node with text is no longer a container", node->getType() == LLXMLNode::TYPE_UNKNOWN);

        LLXMLNodePtr quoted = parse("<v>\"say \\\"hi\\\" \\\\ bye\"</v>");
        ensure("parses", quoted.notNull());
        ensure_equals("escapes removed", quoted->getValue(), std::string("say \"hi\" \\ bye"));

        LLXmlTree tree;
        ensure("the tree parses", tree.parseString("<r name=\"first\" n=\"7\"><c/></r>"));
        std::string name;
        ensure("a string attribute", tree.getRoot()->getAttributeString("name", name));
        ensure_equals("its value", name, std::string("first"));
        S32 n = 0;
        ensure("a number attribute", tree.getRoot()->getAttributeS32("n", n));
        ensure_equals("its value", n, 7);
        ensure("a missing one", !tree.getRoot()->hasAttribute("missing"));
    }

    // The size and precision attributes are read as U32; a number that does not fit, or a negative one, is ignored
    // instead of read with undefined behaviour or wrapped.
    template<> template<>
    void xmlnode_object::test<11>()
    {
        LLXMLNodePtr node = parse("<n size=\" 7\" precision=\"32\"/>");
        ensure("parses", node.notNull());
        ensure_equals("size", node->getLength(), 7U);
        ensure_equals("precision", node->getPrecision(), 32U);

        LLXMLNodePtr bad = parse("<n size=\"-1\" precision=\"99999999999\"/>");
        ensure("parses", bad.notNull());
        ensure_equals("a negative size is ignored", bad->getLength(), 0U);
        ensure_equals("a precision out of range is ignored", bad->getPrecision(), 64U);
    }
}
