/**
 * @file llxmlnode.cpp
 * @author Tom Yedwab
 * @brief LLXMLNode implementation
 *
 * $LicenseInfo:firstyear=2005&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2010, Linden Research, Inc.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation;
 * version 2.1 of the License only.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 *
 * Linden Research, Inc., 945 Battery Street, San Francisco, CA  94111  USA
 * $/LicenseInfo$
 */

#include "linden_common.h"

#include <algorithm>
#include <bit>
#include <cerrno>
#include <charconv>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <map>
#include <string_view>
#include <utility>
#include <vector>

#include "llxmlnode.h"

#include "v3color.h"
#include "v4color.h"
#include "v4coloru.h"
#include "v3math.h"
#include "v3dmath.h"
#include "v4math.h"
#include "llbase64.h"
#include "llquaternion.h"
#include "llsd.h"
#include "llstring.h"
#include "lluuid.h"
#include "lldir.h"

// static
bool LLXMLNode::sStripEscapedStrings = true;
bool LLXMLNode::sStripWhitespaceValues = false;

LLXMLNode::LLXMLNode() :
    mID(""),
    mParser(nullptr),
    mIsAttribute(false),
    mVersionMajor(0),
    mVersionMinor(0),
    mLength(0),
    mPrecision(64),
    mType(TYPE_CONTAINER),
    mEncoding(ENCODING_DEFAULT),
    mLineNumber(-1),
    mParent(nullptr),
    mChildren(nullptr),
    mAttributes(),
    mPrev(nullptr),
    mNext(nullptr),
    mName(nullptr),
    mValue(""),
    mDefault(nullptr)
{
}

LLXMLNode::LLXMLNode(const char* name, bool is_attribute) :
    mID(""),
    mParser(nullptr),
    mIsAttribute(is_attribute),
    mVersionMajor(0),
    mVersionMinor(0),
    mLength(0),
    mPrecision(64),
    mType(TYPE_CONTAINER),
    mEncoding(ENCODING_DEFAULT),
    mLineNumber(-1),
    mParent(nullptr),
    mChildren(nullptr),
    mAttributes(),
    mPrev(nullptr),
    mNext(nullptr),
    mValue(""),
    mDefault(nullptr)
{
    mName = gStringTable.addStringEntry(name);
}

LLXMLNode::LLXMLNode(LLStringTableEntry* name, bool is_attribute) :
    mID(""),
    mParser(nullptr),
    mIsAttribute(is_attribute),
    mVersionMajor(0),
    mVersionMinor(0),
    mLength(0),
    mPrecision(64),
    mType(TYPE_CONTAINER),
    mEncoding(ENCODING_DEFAULT),
    mLineNumber(-1),
    mParent(nullptr),
    mChildren(nullptr),
    mAttributes(),
    mPrev(nullptr),
    mNext(nullptr),
    mName(name),
    mValue(""),
    mDefault(nullptr)
{
}

// copy constructor (except for the children)
LLXMLNode::LLXMLNode(const LLXMLNode& rhs) :
    LLThreadSafeRefCount(rhs), // starts the copy with no references
    mID(rhs.mID),
    mIsAttribute(rhs.mIsAttribute),
    mVersionMajor(rhs.mVersionMajor),
    mVersionMinor(rhs.mVersionMinor),
    mLength(rhs.mLength),
    mPrecision(rhs.mPrecision),
    mType(rhs.mType),
    mEncoding(rhs.mEncoding),
    mLineNumber(0),
    mParser(nullptr),
    mParent(nullptr),
    mChildren(nullptr),
    mAttributes(),
    mPrev(nullptr),
    mNext(nullptr),
    mName(rhs.mName),
    mValue(rhs.mValue),
    mDefault(rhs.mDefault)
{
}

// returns a new copy of this node and all its children
LLXMLNodePtr LLXMLNode::deepCopy()
{
    LLXMLNodePtr newnode = LLXMLNodePtr(new LLXMLNode(*this));
    if (mChildren.notNull())
    {
        for (auto& [name, child] : mChildren->map)
        {
            LLXMLNodePtr temp_ptr_for_gcc(child->deepCopy());
            newnode->addChild(temp_ptr_for_gcc);
        }
    }
    for (auto& [name, attribute] : mAttributes)
    {
        LLXMLNodePtr temp_ptr_for_gcc(attribute->deepCopy());
        newnode->addChild(temp_ptr_for_gcc);
    }

    return newnode;
}

// virtual
LLXMLNode::~LLXMLNode()
{
    // Strictly speaking none of this should be required execept 'delete mChildren'...
    // Sadly, that's only true if we hadn't had reference-counted smart pointers linked
    // in three different directions. This entire class is a frightening, hard-to-maintain
    // mess.
    if (mChildren.notNull())
    {
        for (auto& [name, child] : mChildren->map)
        {
            child->mParent = nullptr;
            child->mNext = nullptr;
            child->mPrev = nullptr;
        }
        mChildren->map.clear();
        mChildren->head = nullptr;
        mChildren->tail = nullptr;
        mChildren = nullptr;
    }
    for (auto& [name, attr] : mAttributes)
    {
        attr->mParent = nullptr;
        attr->mNext = nullptr;
        attr->mPrev = nullptr;
    }
    llassert(mParent == nullptr);
    mDefault = nullptr;
}

bool LLXMLNode::isNull()
{
    return (mName == nullptr);
}

// protected
bool LLXMLNode::removeChild(LLXMLNode *target_child)
{
    if (!target_child)
    {
        return false;
    }
    if (target_child->mIsAttribute)
    {
        LLXMLAttribList::iterator children_itr = mAttributes.find(target_child->mName);
        if (children_itr != mAttributes.end())
        {
            target_child->mParent = nullptr;
            mAttributes.erase(children_itr);
            return true;
        }
    }
    else if (mChildren.notNull())
    {
        LLXMLChildList::iterator children_itr = mChildren->map.find(target_child->mName);
        while (children_itr != mChildren->map.end())
        {
            if (target_child == children_itr->second)
            {
                if (target_child == mChildren->head)
                {
                    mChildren->head = target_child->mNext;
                }
                if (target_child == mChildren->tail)
                {
                    mChildren->tail = target_child->mPrev;
                }

                LLXMLNodePtr prev = target_child->mPrev;
                LLXMLNodePtr next = target_child->mNext;
                if (prev.notNull()) prev->mNext = next;
                if (next.notNull()) next->mPrev = prev;

                target_child->mPrev = nullptr;
                target_child->mNext = nullptr;
                target_child->mParent = nullptr;
                mChildren->map.erase(children_itr);
                if (mChildren->map.empty())
                {
                    mChildren = nullptr;
                }
                return true;
            }
            else if (children_itr->first != target_child->mName)
            {
                break;
            }
            else
            {
                ++children_itr;
            }
        }
    }
    return false;
}

void LLXMLNode::addChild(LLXMLNodePtr& new_child)
{
    if (new_child->mParent != nullptr)
    {
        if (new_child->mParent == this)
        {
            return;
        }
        new_child->mParent->removeChild(new_child);
    }

    new_child->mParent = this;
    if (new_child->mIsAttribute)
    {
        LLXMLAttribList::iterator found_it = mAttributes.find(new_child->mName);
        if (found_it != mAttributes.end())
        {
            removeChild(found_it->second);
        }
        mAttributes.insert(std::make_pair(new_child->mName, new_child));
    }
    else
    {
        if (mChildren.isNull())
        {
            mChildren = new LLXMLChildren();
            mChildren->head = new_child;
            mChildren->tail = new_child;
        }
        mChildren->map.insert(std::make_pair(new_child->mName, new_child));

        if (mChildren->tail != new_child)
        {
            mChildren->tail->mNext = new_child;
            new_child->mPrev = mChildren->tail;
            mChildren->tail = new_child;
        }
    }

    new_child->updateDefault();
}

// virtual
LLXMLNodePtr LLXMLNode::createChild(const char* name, bool is_attribute)
{
    // Todo: validate to make sure node name is valid? (no spaces, etc)
    return createChild(gStringTable.addStringEntry(name), is_attribute);
}

// virtual
LLXMLNodePtr LLXMLNode::createChild(LLStringTableEntry* name, bool is_attribute)
{
    LLXMLNodePtr ret(new LLXMLNode(name, is_attribute));
    ret->mID.clear();

    addChild(ret);
    return ret;
}

bool LLXMLNode::deleteChild(LLXMLNode *child)
{
    if (removeChild(child))
    {
        return true;
    }
    return false;
}

void LLXMLNode::setParent(LLXMLNodePtr& new_parent)
{
    if (new_parent.notNull())
    {
        LLXMLNodePtr this_ptr(this);
        new_parent->addChild(this_ptr);
    }
    else
    {
        if (mParent != nullptr)
        {
            LLXMLNodePtr old_parent = mParent;
            mParent = nullptr;
            old_parent->removeChild(this);
        }
    }
}


void LLXMLNode::updateDefault()
{
    if (mParent != nullptr && !mParent->mDefault.isNull())
    {
        mDefault = nullptr;

        // Find default value in parent's default tree
        if (!mParent->mDefault.isNull())
        {
            findDefault(mParent->mDefault);
        }
    }

    if (mChildren.notNull())
    {
        LLXMLChildList::const_iterator children_itr;
        LLXMLChildList::const_iterator children_end = mChildren->map.end();
        for (children_itr = mChildren->map.begin(); children_itr != children_end; ++children_itr)
        {
            LLXMLNodePtr child = (*children_itr).second;
            child->updateDefault();
        }
    }
}

namespace
{
// Reads the unsigned decimal number at the start of text, after any white space, into value; rest gets what follows
// it. False, with value untouched, when there is none or it does not fit a U32: sscanf("%d") had undefined behaviour
// then, and read "-1" as 4294967295.
bool read_u32(std::string_view text, U32& value, std::string_view* rest = nullptr)
{
    text.remove_prefix(std::min(text.find_first_not_of(" \t\n\v\f\r"), text.size()));
    if (text.starts_with('+')) // sscanf took a plus sign; from_chars does not
    {
        text.remove_prefix(1);
    }
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc())
    {
        return false;
    }
    if (rest)
    {
        *rest = text.substr(end - text.data());
    }
    return true;
}
}

void XMLCALL StartXMLNode(void *userData,
                          const XML_Char *name,
                          const XML_Char **atts)
{
    // Create a new node
    LLXMLNode *new_node_ptr = new LLXMLNode(name, false);

    LLXMLNodePtr new_node = new_node_ptr;
    new_node->mID.clear();
    LLXMLNodePtr ptr_new_node = new_node;

    // Set the parent-child relationship with the current active node
    LLXMLNode* parent = (LLXMLNode *)userData;

    if (nullptr == parent)
    {
        LL_WARNS() << "parent (userData) is NULL; aborting function" << LL_ENDL;
        return;
    }

    new_node_ptr->mParser = parent->mParser;
    new_node_ptr->setLineNumber(XML_GetCurrentLineNumber(*new_node_ptr->mParser));

    // Set the current active node to the new node
    XML_Parser *parser = parent->mParser;
    XML_SetUserData(*parser, (void *)new_node_ptr);

    // Parse attributes
    U32 pos = 0;
    while (atts[pos] != nullptr)
    {
        std::string attr_name = atts[pos];
        std::string attr_value = atts[pos+1];

        // Special cases
        if ('i' == attr_name[0] && "id" == attr_name)
        {
            new_node->mID = attr_value;
        }
        else if ('v' == attr_name[0] && "version" == attr_name)
        {
            U32 version_major = 0;
            U32 version_minor = 0;
            std::string_view rest;
            if (read_u32(attr_value, version_major, &rest))
            {
                if (rest.starts_with('.'))
                {
                    read_u32(rest.substr(1), version_minor); // a missing minor number stays 0
                }
                new_node->mVersionMajor = version_major;
                new_node->mVersionMinor = version_minor;
            }
        }
        else if (('s' == attr_name[0] && "size" == attr_name) || ('l' == attr_name[0] && "length" == attr_name))
        {
            U32 length = 0;
            if (read_u32(attr_value, length))
            {
                new_node->mLength = length;
            }
        }
        else if ('p' == attr_name[0] && "precision" == attr_name)
        {
            U32 precision = 0;
            if (read_u32(attr_value, precision))
            {
                new_node->mPrecision = precision;
            }
        }
        else if ('t' == attr_name[0] && "type" == attr_name)
        {
            if ("boolean" == attr_value)
            {
                new_node->mType = LLXMLNode::TYPE_BOOLEAN;
            }
            else if ("integer" == attr_value)
            {
                new_node->mType = LLXMLNode::TYPE_INTEGER;
            }
            else if ("float" == attr_value)
            {
                new_node->mType = LLXMLNode::TYPE_FLOAT;
            }
            else if ("string" == attr_value)
            {
                new_node->mType = LLXMLNode::TYPE_STRING;
            }
            else if ("uuid" == attr_value)
            {
                new_node->mType = LLXMLNode::TYPE_UUID;
            }
            else if ("noderef" == attr_value)
            {
                new_node->mType = LLXMLNode::TYPE_NODEREF;
            }
        }
        else if ('e' == attr_name[0] && "encoding" == attr_name)
        {
            if ("decimal" == attr_value)
            {
                new_node->mEncoding = LLXMLNode::ENCODING_DECIMAL;
            }
            else if ("hex" == attr_value)
            {
                new_node->mEncoding = LLXMLNode::ENCODING_HEX;
            }
            /*else if (attr_value == "base32")
            {
                new_node->mEncoding = LLXMLNode::ENCODING_BASE32;
            }*/
        }

        // only one attribute child per description
        LLXMLNodePtr attr_node;
        if (!new_node->getAttribute(attr_name.c_str(), attr_node, false))
        {
            attr_node = new LLXMLNode(attr_name.c_str(), true);
            attr_node->setLineNumber(XML_GetCurrentLineNumber(*new_node_ptr->mParser));
        }
        attr_node->setValue(attr_value);
        new_node->addChild(attr_node);

        pos += 2;
    }

    if (parent)
    {
        parent->addChild(new_node);
    }
}

void XMLCALL EndXMLNode(void *userData,
                        const XML_Char *name)
{
    // [FUGLY] Set the current active node to the current node's parent
    LLXMLNode *node = (LLXMLNode *)userData;
    XML_Parser *parser = node->mParser;
    XML_SetUserData(*parser, (void *)node->mParent);
    // The parser is a local of parseBuffer: a node must not keep its address once the parse is over.
    node->mParser = nullptr;
    // SJB: total hack:
    if (LLXMLNode::sStripWhitespaceValues)
    {
        std::string value = node->getValue();
        bool is_empty = true;
        for (std::string::size_type s = 0; s < value.length(); s++)
        {
            char c = value[s];
            if (c != ' ' && c != '\t' && c != '\n')
            {
                is_empty = false;
                break;
            }
        }
        if (is_empty)
        {
            value.clear();
            node->setValue(value);
        }
    }
}

void XMLCALL XMLData(void *userData,
                     const XML_Char *s,
                     int len)
{
    // Appended in place: expat delivers text in many pieces, and copying the whole value for each one made reading
    // a long text quadratic.
    LLXMLNode* current_node = (LLXMLNode *)userData;
    if (LLXMLNode::sStripEscapedStrings)
    {
        if (s[0] == '\"' && s[len-1] == '\"')
        {
            // Special-case: Escaped string.
            std::string unescaped_string;
            for (S32 pos=1; pos<len-1; ++pos)
            {
                if (s[pos] == '\\' && s[pos+1] == '\\')
                {
                    unescaped_string.append("\\");
                    ++pos;
                }
                else if (s[pos] == '\\' && s[pos+1] == '\"')
                {
                    unescaped_string.append("\"");
                    ++pos;
                }
                else
                {
                    unescaped_string.append(&s[pos], 1);
                }
            }
            current_node->appendValue(unescaped_string);
            return;
        }
    }
    current_node->appendValue(std::string_view(s, len));
}



// static
bool LLXMLNode::updateNode(
    LLXMLNodePtr& node,
    LLXMLNodePtr& update_node)
{

    if (!node || !update_node)
    {
        LL_WARNS() << "Node invalid" << LL_ENDL;
        return false;
    }

    //update the node value
    node->mValue = update_node->mValue;

    //update all attribute values
    LLXMLAttribList::const_iterator itor;

    for(itor = update_node->mAttributes.begin(); itor != update_node->mAttributes.end(); ++itor)
    {
        const LLStringTableEntry* attribNameEntry = (*itor).first;
        LLXMLNodePtr updateAttribNode = (*itor).second;

        LLXMLNodePtr attribNode;

        node->getAttribute(attribNameEntry, attribNode, false);

        if (attribNode)
        {
            attribNode->mValue = updateAttribNode->mValue;
        }
    }

    //update all of node's children with updateNodes children that match name
    LLXMLNodePtr child = node->getFirstChild();
    LLXMLNodePtr last_child = child;
    LLXMLNodePtr updateChild;

    for (updateChild = update_node->getFirstChild(); updateChild.notNull();
         updateChild = updateChild->getNextSibling())
    {
        while(child.notNull())
        {
            std::string nodeName;
            std::string updateName;

            updateChild->getAttributeString("name", updateName);
            child->getAttributeString("name", nodeName);


            //if it's a combobox there's no name, but there is a value
            if (updateName.empty())
            {
                updateChild->getAttributeString("value", updateName);
                child->getAttributeString("value", nodeName);
            }

            if ((nodeName != "") && (updateName == nodeName))
            {
                updateNode(child, updateChild);
                last_child = child;
                child = child->getNextSibling();
                if (child.isNull())
                {
                    child = node->getFirstChild();
                }
                break;
            }

            child = child->getNextSibling();
            if (child.isNull())
            {
                child = node->getFirstChild();
            }
            if (child == last_child)
            {
                break;
            }
        }
    }

    return true;
}

// static
bool LLXMLNode::parseFile(const std::string& filename, LLXMLNodePtr& node, LLXMLNode* defaults_tree)
{
    std::string xml = LLFile::getContents(filename);
    if (xml.empty())
    {
        LL_WARNS("XMLNode") << "no XML file: " << filename << LL_ENDL;
    }
    else if (parseBuffer(xml.data(), xml.size(), node, defaults_tree))
    {
        return true;
    }

    node = nullptr;
    return false;
}

// static
bool LLXMLNode::parseBuffer(
    const char* buffer,
    U64 length,
    LLXMLNodePtr& node,
    LLXMLNode* defaults)
{
    // Init
    XML_Parser my_parser = XML_ParserCreate(nullptr);
    XML_SetElementHandler(my_parser, StartXMLNode, EndXMLNode);
    XML_SetCharacterDataHandler(my_parser, XMLData);

    // Create a root node
    LLXMLNode *file_node_ptr = new LLXMLNode("XML", false);
    LLXMLNodePtr file_node = file_node_ptr;

    file_node->mParser = &my_parser;

    XML_SetUserData(my_parser, file_node_ptr);

    // Do the parsing
    bool success = XML_STATUS_OK == XML_Parse(my_parser, buffer, (int)length, true);
    if (!success)
    {
#ifdef LL_RELEASE_WITH_DEBUG_INFO
        LL_ERRS() << "";
#elif defined LL_DEBUG
        LL_ERRS() << "";
#else
        LL_WARNS() << "";
#endif //LL_RELEASE_WITH_DEBUG_INFO
        LL_CONT<< "Error parsing xml error code: "
                << XML_ErrorString(XML_GetErrorCode(my_parser))
                << " on line " << XML_GetCurrentLineNumber(my_parser)
                << ", column " << XML_GetCurrentColumnNumber(my_parser)
                << LL_ENDL;
    }

    // Deinit
    XML_ParserFree(my_parser);

    if (!success)
        return false;

    if (!file_node->mChildren || file_node->mChildren->map.size() != 1)
    {
        LL_WARNS() << "Parse failure - wrong number of top-level nodes xml."
                << LL_ENDL;
        node = nullptr;
        return false;
    }

    LLXMLNode *return_node = file_node->mChildren->map.begin()->second;

    return_node->setDefault(defaults);
    return_node->updateDefault();

    node = return_node;
    return true;
}

bool LLXMLNode::isFullyDefault()
{
    if (mDefault.isNull())
    {
        return false;
    }
    bool has_default_value = (mValue == mDefault->mValue);
    bool has_default_attribute = (mIsAttribute == mDefault->mIsAttribute);
    bool has_default_type = mIsAttribute || (mType == mDefault->mType);
    bool has_default_encoding = mIsAttribute || (mEncoding == mDefault->mEncoding);
    bool has_default_precision = mIsAttribute || (mPrecision == mDefault->mPrecision);
    bool has_default_length = mIsAttribute || (mLength == mDefault->mLength);

    if (has_default_value
        && has_default_type
        && has_default_encoding
        && has_default_precision
        && has_default_length
        && has_default_attribute)
    {
        if (mChildren.notNull())
        {
            LLXMLChildList::const_iterator children_itr;
            LLXMLChildList::const_iterator children_end = mChildren->map.end();
            for (children_itr = mChildren->map.begin(); children_itr != children_end; ++children_itr)
            {
                LLXMLNodePtr child = (*children_itr).second;
                if (!child->isFullyDefault())
                {
                    return false;
                }
            }
        }
        return true;
    }

    return false;
}

// static
bool LLXMLNode::getLayeredXMLNode(LLXMLNodePtr& root,
                                  const std::vector<std::string>& paths)
{
    if (paths.empty()) return false;

    const std::string& filename = paths.front();
    if (filename.empty())
    {
        return false;
    }

    if (!LLXMLNode::parseFile(filename, root, nullptr))
    {
        LL_WARNS() << "Problem reading UI description file: " << filename << " " << errno << LL_ENDL;
        return false;
    }

    LLXMLNodePtr updateRoot;

    std::vector<std::string>::const_iterator itor;

    // We've already dealt with the first item, skip that one
    for (itor = paths.begin() + 1; itor != paths.end(); ++itor)
    {
        const std::string& layer_filename = *itor;
        if(layer_filename.empty() || layer_filename == filename)
        {
            // no localized version of this file, that's ok, keep looking
            continue;
        }

        if (!LLXMLNode::parseFile(layer_filename, updateRoot, nullptr))
        {
            LL_WARNS() << "Problem reading localized UI description file: " << layer_filename << LL_ENDL;
            return false;
        }

        std::string nodeName;
        std::string updateName;

        updateRoot->getAttributeString("name", updateName);
        root->getAttributeString("name", nodeName);

        if (updateName == nodeName)
        {
            LLXMLNode::updateNode(root, updateRoot);
        }
    }

    return true;
}

// static
void LLXMLNode::writeHeaderToFile(LLFILE *out_file)
{
    fprintf(out_file, "<?xml version=\"1.0\" encoding=\"utf-8\" standalone=\"yes\" ?>\n");
}

void LLXMLNode::writeToFile(LLFILE *out_file, const std::string& indent, bool use_type_decorations)
{
    if (isFullyDefault())
    {
        // Don't write out nodes that are an exact match to defaults
        return;
    }

    std::ostringstream ostream;
    writeToOstream(ostream, indent, use_type_decorations);
    std::string outstring = ostream.str();
    size_t written = fwrite(outstring.c_str(), 1, outstring.length(), out_file);
    if (written != outstring.length())
    {
        LL_WARNS() << "Short write" << LL_ENDL;
    }
}

void LLXMLNode::writeToOstream(std::ostream& output_stream, const std::string& indent, bool use_type_decorations)
{
    if (isFullyDefault())
    {
        // Don't write out nodes that are an exact match to defaults
        return;
    }

    bool has_default_type = mDefault.isNull()?false:(mType == mDefault->mType);
    bool has_default_encoding = mDefault.isNull()?false:(mEncoding == mDefault->mEncoding);
    bool has_default_precision = mDefault.isNull()?false:(mPrecision == mDefault->mPrecision);
    bool has_default_length = mDefault.isNull()?false:(mLength == mDefault->mLength);

    // stream the name
    output_stream << indent << "<" << mName->mString << "\n";

    if (use_type_decorations)
    {
        // ID
        if (mID != "")
        {
            output_stream << indent << " id=\"" << mID << "\"\n";
        }

        // Type
        if (!has_default_type)
        {
            switch (mType)
            {
            case TYPE_BOOLEAN:
                output_stream << indent << " type=\"boolean\"\n";
                break;
            case TYPE_INTEGER:
                output_stream << indent << " type=\"integer\"\n";
                break;
            case TYPE_FLOAT:
                output_stream << indent << " type=\"float\"\n";
                break;
            case TYPE_STRING:
                output_stream << indent << " type=\"string\"\n";
                break;
            case TYPE_UUID:
                output_stream << indent << " type=\"uuid\"\n";
                break;
            case TYPE_NODEREF:
                output_stream << indent << " type=\"noderef\"\n";
                break;
            default:
                // default on switch(enum) eliminates a warning on linux
                break;
            };
        }

        // Encoding
        if (!has_default_encoding)
        {
            switch (mEncoding)
            {
            case ENCODING_DECIMAL:
                output_stream << indent << " encoding=\"decimal\"\n";
                break;
            case ENCODING_HEX:
                output_stream << indent << " encoding=\"hex\"\n";
                break;
            /*case ENCODING_BASE32:
                output_stream << indent << " encoding=\"base32\"\n";
                break;*/
            default:
                // default on switch(enum) eliminates a warning on linux
                break;
            };
        }

        // Precision
        if (!has_default_precision && (mType == TYPE_INTEGER || mType == TYPE_FLOAT))
        {
            output_stream << indent << " precision=\"" << mPrecision << "\"\n";
        }

        // Version
        if (mVersionMajor > 0 || mVersionMinor > 0)
        {
            output_stream << indent << " version=\"" << mVersionMajor << "." << mVersionMinor << "\"\n";
        }

        // Array length
        if (!has_default_length && mLength > 0)
        {
            output_stream << indent << " length=\"" << mLength << "\"\n";
        }
    }

    {
        // Write out attributes
        LLXMLAttribList::const_iterator attr_itr;
        LLXMLAttribList::const_iterator attr_end = mAttributes.end();
        for (attr_itr = mAttributes.begin(); attr_itr != attr_end; ++attr_itr)
        {
            LLXMLNodePtr child = (*attr_itr).second;
            if (child->mDefault.isNull() || child->mDefault->mValue != child->mValue)
            {
                std::string attr = child->mName->mString;
                if (use_type_decorations
                    && (attr == "id" ||
                        attr == "type" ||
                        attr == "encoding" ||
                        attr == "precision" ||
                        attr == "version" ||
                        attr == "length"))
                {
                    continue; // skip built-in attributes
                }

                std::string attr_str = llformat(" %s=\"%s\"",
                                             attr.c_str(),
                                             escapeXML(child->mValue).c_str());
                output_stream << indent << attr_str << "\n";
            }
        }
    }

    // erase last \n before attaching final > or />
    output_stream.seekp(-1, std::ios::cur);

    if (mChildren.isNull() && mValue == "")
    {
        output_stream << " />\n";
        return;
    }
    else
    {
        output_stream << ">\n";
        if (mChildren.notNull())
        {
            // stream non-attributes
            std::string next_indent = indent + "    ";
            for (LLXMLNode* child = getFirstChild(); child; child = child->getNextSibling())
            {
                child->writeToOstream(output_stream, next_indent, use_type_decorations);
            }
        }
        if (!mValue.empty())
        {
            std::string contents = getTextContents();
            output_stream << indent << "    " << escapeXML(contents) << "\n";
        }
        output_stream << indent << "</" << mName->mString << ">\n";
    }
}

void LLXMLNode::findName(const std::string& name, LLXMLNodeList &results)
{
    LLStringTableEntry* name_entry = gStringTable.checkStringEntry(name);
    if (name_entry == mName)
    {
        results.insert(std::make_pair(this->mName->mString, this));
        return;
    }
    if (mChildren.notNull())
    {
        LLXMLChildList::const_iterator children_itr;
        LLXMLChildList::const_iterator children_end = mChildren->map.end();
        for (children_itr = mChildren->map.begin(); children_itr != children_end; ++children_itr)
        {
            LLXMLNodePtr child = (*children_itr).second;
            child->findName(name_entry, results);
        }
    }
}

void LLXMLNode::findName(LLStringTableEntry* name, LLXMLNodeList &results)
{
    if (name == mName)
    {
        results.insert(std::make_pair(this->mName->mString, this));
        return;
    }
    if (mChildren.notNull())
    {
        LLXMLChildList::const_iterator children_itr;
        LLXMLChildList::const_iterator children_end = mChildren->map.end();
        for (children_itr = mChildren->map.begin(); children_itr != children_end; ++children_itr)
        {
            LLXMLNodePtr child = (*children_itr).second;
            child->findName(name, results);
        }
    }
}

bool LLXMLNode::getChild(const char* name, LLXMLNodePtr& node, bool use_default_if_missing)
{
    return getChild(gStringTable.checkStringEntry(name), node, use_default_if_missing);
}

bool LLXMLNode::getChild(const LLStringTableEntry* name, LLXMLNodePtr& node, bool use_default_if_missing)
{
    if (mChildren.notNull())
    {
        LLXMLChildList::const_iterator child_itr = mChildren->map.find(name);
        if (child_itr != mChildren->map.end())
        {
            node = (*child_itr).second;
            return true;
        }
    }
    if (use_default_if_missing && !mDefault.isNull())
    {
        return mDefault->getChild(name, node, false);
    }
    node = nullptr;
    return false;
}

void LLXMLNode::getChildren(const char* name, LLXMLNodeList &children, bool use_default_if_missing) const
{
    getChildren(gStringTable.checkStringEntry(name), children, use_default_if_missing);
}

void LLXMLNode::getChildren(const LLStringTableEntry* name, LLXMLNodeList &children, bool use_default_if_missing) const
{
    if (mChildren.notNull())
    {
        LLXMLChildList::const_iterator child_itr = mChildren->map.find(name);
        if (child_itr != mChildren->map.end())
        {
            LLXMLChildList::const_iterator children_end = mChildren->map.end();
            while (child_itr != children_end)
            {
                LLXMLNodePtr child = (*child_itr).second;
                if (name != child->mName)
                {
                    break;
                }
                children.insert(std::make_pair(child->mName->mString, child));
                child_itr++;
            }
        }
    }
    if (children.size() == 0 && use_default_if_missing && !mDefault.isNull())
    {
        mDefault->getChildren(name, children, false);
    }
}

bool LLXMLNode::getAttribute(const char* name, LLXMLNodePtr& node, bool use_default_if_missing)
{
    return getAttribute(gStringTable.checkStringEntry(name), node, use_default_if_missing);
}

bool LLXMLNode::getAttribute(const LLStringTableEntry* name, LLXMLNodePtr& node, bool use_default_if_missing)
{
    LLXMLAttribList::const_iterator child_itr = mAttributes.find(name);
    if (child_itr != mAttributes.end())
    {
        node = (*child_itr).second;
        return true;
    }
    if (use_default_if_missing && !mDefault.isNull())
    {
        return mDefault->getAttribute(name, node, false);
    }

    return false;
}

bool LLXMLNode::setAttributeString(const char* attr, const std::string& value)
{
    LLStringTableEntry* name = gStringTable.checkStringEntry(attr);
    LLXMLAttribList::const_iterator child_itr = mAttributes.find(name);
    if (child_itr != mAttributes.end())
    {
        LLXMLNodePtr node = (*child_itr).second;
        node->setValue(value);
        return true;
    }
    return false;
}

bool LLXMLNode::hasAttribute(const char* name )
{
    LLXMLNodePtr node;
    return getAttribute(name, node);
}

bool LLXMLNode::getAttributeBOOL(const char* name, bool& value )
{
    LLXMLNodePtr node;
    return (getAttribute(name, node) && node->getBoolValue(1, &value));
}

bool LLXMLNode::getAttributeU8(const char* name, U8& value )
{
    LLXMLNodePtr node;
    return (getAttribute(name, node) && node->getByteValue(1, &value));
}

// A value outside the type's range is refused, as LLStringUtil::convertToS8 and the others refuse it, instead of
// wrapping (300 read as an S8 gave 44).
bool LLXMLNode::getAttributeS8(const char* name, S8& value )
{
    LLXMLNodePtr node;
    S32 val{};
    if (!(getAttribute(name, node) && node->getIntValue(1, &val)) || !std::in_range<S8>(val))
    {
        return false;
    }
    value = static_cast<S8>(val);
    return true;
}

bool LLXMLNode::getAttributeU16(const char* name, U16& value )
{
    LLXMLNodePtr node;
    U32 val{};
    if (!(getAttribute(name, node) && node->getUnsignedValue(1, &val)) || !std::in_range<U16>(val))
    {
        return false;
    }
    value = static_cast<U16>(val);
    return true;
}

bool LLXMLNode::getAttributeS16(const char* name, S16& value )
{
    LLXMLNodePtr node;
    S32 val{};
    if (!(getAttribute(name, node) && node->getIntValue(1, &val)) || !std::in_range<S16>(val))
    {
        return false;
    }
    value = static_cast<S16>(val);
    return true;
}

bool LLXMLNode::getAttributeU32(const char* name, U32& value )
{
    LLXMLNodePtr node;
    return (getAttribute(name, node) && node->getUnsignedValue(1, &value));
}

bool LLXMLNode::getAttributeS32(const char* name, S32& value )
{
    LLXMLNodePtr node;
    return (getAttribute(name, node) && node->getIntValue(1, &value));
}

bool LLXMLNode::getAttributeF32(const char* name, F32& value )
{
    LLXMLNodePtr node;
    return (getAttribute(name, node) && node->getFloatValue(1, &value));
}

bool LLXMLNode::getAttributeF64(const char* name, F64& value )
{
    LLXMLNodePtr node;
    return (getAttribute(name, node) && node->getDoubleValue(1, &value));
}

bool LLXMLNode::getAttributeColor(const char* name, LLColor4& value )
{
    LLXMLNodePtr node;
    return (getAttribute(name, node) && node->getFloatValue(4, value.mV));
}

bool LLXMLNode::getAttributeColor4(const char* name, LLColor4& value )
{
    LLXMLNodePtr node;
    return (getAttribute(name, node) && node->getFloatValue(4, value.mV));
}

bool LLXMLNode::getAttributeColor4U(const char* name, LLColor4U& value )
{
    LLXMLNodePtr node;
    return (getAttribute(name, node) && node->getByteValue(4, value.mV));
}

bool LLXMLNode::getAttributeVector3(const char* name, LLVector3& value )
{
    LLXMLNodePtr node;
    return (getAttribute(name, node) && node->getFloatValue(3, value.mV));
}

bool LLXMLNode::getAttributeVector3d(const char* name, LLVector3d& value )
{
    LLXMLNodePtr node;
    return (getAttribute(name, node) && node->getDoubleValue(3, value.mdV));
}

bool LLXMLNode::getAttributeQuat(const char* name, LLQuaternion& value )
{
    LLXMLNodePtr node;
    return (getAttribute(name, node) && node->getFloatValue(4, value.mQ));
}

bool LLXMLNode::getAttributeUUID(const char* name, LLUUID& value )
{
    LLXMLNodePtr node;
    return (getAttribute(name, node) && node->getUUIDValue(1, &value));
}

bool LLXMLNode::getAttributeString(const char* name, std::string& value )
{
    LLXMLNodePtr node;
    if (!getAttribute(name, node))
    {
        return false;
    }
    value = node->getValue();
    return true;
}

LLXMLNodePtr LLXMLNode::getRoot()
{
    if (mParent == nullptr)
    {
        return this;
    }
    return mParent->getRoot();
}

/*static */
const char *LLXMLNode::skipWhitespace(const char *str)
{
    // skip whitespace characters
    while (str[0] == ' ' || str[0] == '\t' || str[0] == '\n') ++str;
    return str;
}

/*static */
const char *LLXMLNode::skipNonWhitespace(const char *str)
{
    // skip non-whitespace characters
    while (str[0] != ' ' && str[0] != '\t' && str[0] != '\n' && str[0] != 0) ++str;
    return str;
}

/*static */
const char *LLXMLNode::parseInteger(const char *str, U64 *dest, bool *is_negative, U32 precision, Encoding encoding)
{
    *dest = 0;
    *is_negative = false;

    str = skipWhitespace(str);

    if (str[0] == 0) return nullptr;

    if (encoding == ENCODING_DECIMAL || encoding == ENCODING_DEFAULT)
    {
        if (str[0] == '+')
        {
            ++str;
        }
        if (str[0] == '-')
        {
            *is_negative = true;
            ++str;
        }

        str = skipWhitespace(str);

        U64 ret = 0;
        while (str[0] >= '0' && str[0] <= '9')
        {
            ret *= 10;
            ret += str[0] - '0';
            ++str;
        }

        if (str[0] == '.')
        {
            // If there is a fractional part, skip it
            str = skipNonWhitespace(str);
        }

        *dest = ret;
        return str;
    }
    if (encoding == ENCODING_HEX)
    {
        U64 ret = 0;
        str = skipWhitespace(str);
        for (U32 pos=0; pos<(precision/4); ++pos)
        {
            ret <<= 4;
            str = skipWhitespace(str);
            if (str[0] >= '0' && str[0] <= '9')
            {
                ret += str[0] - '0';
            }
            else if (str[0] >= 'a' && str[0] <= 'f')
            {
                ret += str[0] - 'a' + 10;
            }
            else if (str[0] >= 'A' && str[0] <= 'F')
            {
                ret += str[0] - 'A' + 10;
            }
            else
            {
                return nullptr;
            }
            ++str;
        }

        *dest = ret;
        return str;
    }
    return nullptr;
}

// 25 elements - decimal expansions of 1/(2^n), multiplied by 10 each iteration
const U64 float_coeff_table[] =
    { 5, 25, 125, 625, 3125,
      15625, 78125, 390625, 1953125, 9765625,
      48828125, 244140625, 1220703125, 6103515625LL, 30517578125LL,
      152587890625LL, 762939453125LL, 3814697265625LL, 19073486328125LL, 95367431640625LL,
      476837158203125LL, 2384185791015625LL, 11920928955078125LL, 59604644775390625LL, 298023223876953125LL };

// 36 elements - decimal expansions of 1/(2^n) after the last 28, truncated, no multiply each iteration
const U64 float_coeff_table_2[] =
    {  149011611938476562LL,74505805969238281LL,
       37252902984619140LL, 18626451492309570LL, 9313225746154785LL, 4656612873077392LL,
       2328306436538696LL,  1164153218269348LL,  582076609134674LL,  291038304567337LL,
       145519152283668LL,   72759576141834LL,    36379788070917LL,   18189894035458LL,
       9094947017729LL,     4547473508864LL,     2273736754432LL,    1136868377216LL,
       568434188608LL,      284217094304LL,      142108547152LL,     71054273576LL,
       35527136788LL,       17763568394LL,       8881784197LL,       4440892098LL,
       2220446049LL,        1110223024LL,        555111512LL,        277555756LL,
       138777878,         69388939,          34694469,         17347234,
       8673617,           4336808,           2168404,          1084202,
       542101,            271050,            135525,           67762,
    };

/*static */
const char *LLXMLNode::parseFloat(const char *str, F64 *dest, U32 precision, Encoding encoding)
{
    str = skipWhitespace(str);

    if (str[0] == 0) return nullptr;

    if (encoding == ENCODING_DECIMAL || encoding == ENCODING_DEFAULT)
    {
        str = skipWhitespace(str);

        // <FS> Fix potential heap buffer overflow from using memcmp in llxmlnode; by Sovereign Engineer
        //if (memcmp(str, "inf", 3) == 0)
        if (strncmp(str, "inf", 3) == 0)
        // </FS>
        {
            *dest = std::numeric_limits<F64>::infinity();
            return str + 3;
        }
        // <FS> Fix potential heap buffer overflow from using memcmp in llxmlnode; by Sovereign Engineer
        //if (memcmp(str, "-inf", 4) == 0)
        if (strncmp(str, "-inf", 4) == 0)
        // </FS>
        {
            *dest = -std::numeric_limits<F64>::infinity();
            return str + 4;
        }
        // <FS> Fix potential heap buffer overflow from using memcmp in llxmlnode; by Sovereign Engineer
        //if (memcmp(str, "1.#INF", 6) == 0)
        if (strncmp(str, "1.#INF", 6) == 0)
        // </FS>
        {
            *dest = std::numeric_limits<F64>::infinity();
            return str + 6;
        }
        // <FS> Fix potential heap buffer overflow from using memcmp in llxmlnode; by Sovereign Engineer
        //if (memcmp(str, "-1.#INF", 7) == 0)
        if (strncmp(str, "-1.#INF", 7) == 0)
        // </FS>
        {
            *dest = -std::numeric_limits<F64>::infinity();
            return str + 7;
        }

        F64 negative = 1.0f;
        if (str[0] == '+')
        {
            ++str;
        }
        if (str[0] == '-')
        {
            negative = -1.0f;
            ++str;
        }

        const char* base_str = str;
        str = skipWhitespace(str);

        // Parse the integer part of the expression
        U64 int_part = 0;
        while (str[0] >= '0' && str[0] <= '9')
        {
            int_part *= 10;
            int_part += U64(str[0] - '0');
            ++str;
        }

        U64 f_part = 0;//, f_decimal = 1;
        if (str[0] == '.')
        {
            ++str;
            U64 remainder = 0;
            U32 pos = 0;
            // Parse the decimal part of the expression
            while (str[0] >= '0' && str[0] <= '9' && pos < 25)
            {
                remainder = (remainder*10) + U64(str[0] - '0');
                f_part <<= 1;
                //f_decimal <<= 1;
                // Check the n'th bit
                if (remainder >= float_coeff_table[pos])
                {
                    remainder -= float_coeff_table[pos];
                    f_part |= 1;
                }
                ++pos;
                ++str;
            }
            if (pos == 25)
            {
                // Drop any excessive digits
                while (str[0] >= '0' && str[0] <= '9')
                {
                    ++str;
                }
            }
            else
            {
                while (pos < 25)
                {
                    remainder *= 10;
                    f_part <<= 1;
                    //f_decimal <<= 1;
                    // Check the n'th bit
                    if (remainder >= float_coeff_table[pos])
                    {
                        remainder -= float_coeff_table[pos];
                        f_part |= 1;
                    }
                    ++pos;
                }
            }
            pos = 0;
            while (pos < 36)
            {
                f_part <<= 1;
                //f_decimal <<= 1;
                if (remainder >= float_coeff_table_2[pos])
                {
                    remainder -= float_coeff_table_2[pos];
                    f_part |= 1;
                }
                ++pos;
            }
        }

        F64 ret = F64(int_part) + (F64(f_part)/F64(1LL<<61));

        F64 exponent = 1.f;
        if (str[0] == 'e')
        {
            // Scientific notation!
            ++str;
            U64 exp;
            bool is_negative;
            str = parseInteger(str, &exp, &is_negative, 64, ENCODING_DECIMAL);
            if (str == nullptr)
            {
                exp = 1;
            }
            F64 exp_d = F64(exp) * (is_negative?-1:1);
            exponent = pow(10.0, exp_d);
        }

        if (str == base_str)
        {
            // no digits parsed
            return nullptr;
        }
        else
        {
            *dest = ret*negative*exponent;
            return str;
        }
    }
    if (encoding == ENCODING_HEX)
    {
        U64 bytes_dest;
        bool is_negative;
        str = parseInteger(str, &bytes_dest, &is_negative, precision, ENCODING_HEX);
        // Upcast to F64
        switch (precision)
        {
        case 32:
            {
                U32 short_dest = (U32)bytes_dest;
                F32 ret_val = std::bit_cast<F32>(short_dest);
                *dest = ret_val;
            }
            break;
        case 64:
            *dest = std::bit_cast<F64>(bytes_dest);
            break;
        default:
            return nullptr;
        }
        return str;
    }
    return nullptr;
}

U32 LLXMLNode::getBoolValue(U32 expected_length, bool *array)
{
    llassert(array);

    // Check type - accept booleans or strings
    if (mType != TYPE_BOOLEAN && mType != TYPE_STRING && mType != TYPE_UNKNOWN)
    {
        return 0;
    }
    if (expected_length == 0)
    {
        return 0; // getStringValue asserts a non-null array, and an empty vector may have none
    }

    std::vector<std::string> str_array(expected_length);

    U32 length = getStringValue(expected_length, str_array.data());

    U32 ret_length = 0;
    for (U32 i=0; i<length; ++i)
    {
        LLStringUtil::toLower(str_array[i]);
        if (str_array[i] == "false")
        {
            array[ret_length++] = false;
        }
        else if (str_array[i] == "true")
        {
            array[ret_length++] = true;
        }
    }

#if LL_DEBUG
    if (ret_length != expected_length)
    {
        LL_DEBUGS() << "LLXMLNode::getBoolValue() failed for node named '"
            << mName->mString << "' -- expected " << expected_length << " but "
            << "only found " << ret_length << LL_ENDL;
    }
#endif
    return ret_length;
}

U32 LLXMLNode::getByteValue(U32 expected_length, U8 *array, Encoding encoding)
{
    llassert(array);

    // Check type - accept bytes or integers (below 256 only)
    if (mType != TYPE_INTEGER
        && mType != TYPE_UNKNOWN)
    {
        return 0;
    }

    if (mLength > 0 && mLength != expected_length)
    {
        LL_WARNS() << "XMLNode::getByteValue asked for " << expected_length
            << " elements, while node has " << mLength << LL_ENDL;
        return 0;
    }

    if (encoding == ENCODING_DEFAULT)
    {
        encoding = mEncoding;
    }

    const char *value_string = mValue.c_str();

    U32 i;
    for (i=0; i<expected_length; ++i)
    {
        U64 value;
        bool is_negative;
        value_string = parseInteger(value_string, &value, &is_negative, 8, encoding);
        if (value_string == nullptr)
        {
            break;
        }
        if (value > 255 || is_negative)
        {
            LL_WARNS() << "getByteValue: Value outside of valid range." << LL_ENDL;
            break;
        }
        array[i] = U8(value);
    }
#if LL_DEBUG
    if (i != expected_length)
    {
        LL_DEBUGS() << "LLXMLNode::getByteValue() failed for node named '"
            << mName->mString << "' -- expected " << expected_length << " but "
            << "only found " << i << LL_ENDL;
    }
#endif
    return i;
}

U32 LLXMLNode::getIntValue(U32 expected_length, S32 *array, Encoding encoding)
{
    llassert(array);

    // Check type - accept bytes or integers
    if (mType != TYPE_INTEGER && mType != TYPE_UNKNOWN)
    {
        return 0;
    }

    if (mLength > 0 && mLength != expected_length)
    {
        LL_WARNS() << "XMLNode::getIntValue asked for " << expected_length
            << " elements, while node has " << mLength << LL_ENDL;
        return 0;
    }

    if (encoding == ENCODING_DEFAULT)
    {
        encoding = mEncoding;
    }

    const char *value_string = mValue.c_str();

    U32 i = 0;
    for (i=0; i<expected_length; ++i)
    {
        U64 value;
        bool is_negative;
        value_string = parseInteger(value_string, &value, &is_negative, 32, encoding);
        if (value_string == nullptr)
        {
            break;
        }
        // -2147483648 is in range; negating S32(value) for it overflowed
        if (value > (is_negative ? 0x80000000ull : 0x7fffffffull))
        {
            LL_WARNS() << "getIntValue: Value outside of valid range." << LL_ENDL;
            break;
        }
        array[i] = static_cast<S32>(is_negative ? -static_cast<S64>(value) : static_cast<S64>(value));
    }

#if LL_DEBUG
    if (i != expected_length)
    {
        LL_DEBUGS() << "LLXMLNode::getIntValue() failed for node named '"
            << mName->mString << "' -- expected " << expected_length << " but "
            << "only found " << i << LL_ENDL;
    }
#endif
    return i;
}

U32 LLXMLNode::getUnsignedValue(U32 expected_length, U32 *array, Encoding encoding)
{
    llassert(array);

    // Check type - accept bytes or integers
    if (mType != TYPE_INTEGER && mType != TYPE_UNKNOWN)
    {
        return 0;
    }

    if (mLength > 0 && mLength != expected_length)
    {
        LL_WARNS() << "XMLNode::getUnsignedValue asked for " << expected_length
            << " elements, while node has " << mLength << LL_ENDL;
        return 0;
    }

    if (encoding == ENCODING_DEFAULT)
    {
        encoding = mEncoding;
    }

    const char *value_string = mValue.c_str();

    U32 i = 0;
    // Int type
    for (i=0; i<expected_length; ++i)
    {
        U64 value;
        bool is_negative;
        value_string = parseInteger(value_string, &value, &is_negative, 32, encoding);
        if (value_string == nullptr)
        {
            break;
        }
        if (is_negative || value > 0xffffffff)
        {
            LL_WARNS() << "getUnsignedValue: Value outside of valid range." << LL_ENDL;
            break;
        }
        array[i] = U32(value);
    }

#if LL_DEBUG
    if (i != expected_length)
    {
        LL_DEBUGS() << "LLXMLNode::getUnsignedValue() failed for node named '"
            << mName->mString << "' -- expected " << expected_length << " but "
            << "only found " << i << LL_ENDL;
    }
#endif

    return i;
}

U32 LLXMLNode::getLongValue(U32 expected_length, U64 *array, Encoding encoding)
{
    llassert(array);

    // Check type - accept bytes or integers
    if (mType != TYPE_INTEGER && mType != TYPE_UNKNOWN)
    {
        return 0;
    }

    if (mLength > 0 && mLength != expected_length)
    {
        LL_WARNS() << "XMLNode::getLongValue asked for " << expected_length << " elements, while node has " << mLength << LL_ENDL;
        return 0;
    }

    if (encoding == ENCODING_DEFAULT)
    {
        encoding = mEncoding;
    }

    const char *value_string = mValue.c_str();

    U32 i = 0;
    // Int type
    for (i=0; i<expected_length; ++i)
    {
        U64 value;
        bool is_negative;
        value_string = parseInteger(value_string, &value, &is_negative, 64, encoding);
        if (value_string == nullptr)
        {
            break;
        }
        if (is_negative)
        {
            LL_WARNS() << "getLongValue: Value outside of valid range." << LL_ENDL;
            break;
        }
        array[i] = value;
    }

#if LL_DEBUG
    if (i != expected_length)
    {
        LL_DEBUGS() << "LLXMLNode::getLongValue() failed for node named '"
            << mName->mString << "' -- expected " << expected_length << " but "
            << "only found " << i << LL_ENDL;
    }
#endif

    return i;
}

U32 LLXMLNode::getFloatValue(U32 expected_length, F32 *array, Encoding encoding)
{
    llassert(array);

    // Check type - accept only floats or doubles
    if (mType != TYPE_FLOAT && mType != TYPE_UNKNOWN)
    {
        return 0;
    }

    if (mLength > 0 && mLength != expected_length)
    {
        LL_WARNS() << "XMLNode::getFloatValue asked for " << expected_length << " elements, while node has " << mLength << LL_ENDL;
        return 0;
    }

    if (encoding == ENCODING_DEFAULT)
    {
        encoding = mEncoding;
    }

    const char *value_string = mValue.c_str();

    U32 i;
    for (i=0; i<expected_length; ++i)
    {
        F64 value;
        value_string = parseFloat(value_string, &value, 32, encoding);
        if (value_string == nullptr)
        {
            break;
        }
        array[i] = F32(value);
    }
#if LL_DEBUG
    if (i != expected_length)
    {
        LL_DEBUGS() << "LLXMLNode::getFloatValue() failed for node named '"
            << mName->mString << "' -- expected " << expected_length << " but "
            << "only found " << i << LL_ENDL;
    }
#endif
    return i;
}

U32 LLXMLNode::getDoubleValue(U32 expected_length, F64 *array, Encoding encoding)
{
    llassert(array);

    // Check type - accept only floats or doubles
    if (mType != TYPE_FLOAT && mType != TYPE_UNKNOWN)
    {
        return 0;
    }

    if (mLength > 0 && mLength != expected_length)
    {
        LL_WARNS() << "XMLNode::getDoubleValue asked for " << expected_length << " elements, while node has " << mLength << LL_ENDL;
        return 0;
    }

    if (encoding == ENCODING_DEFAULT)
    {
        encoding = mEncoding;
    }

    const char *value_string = mValue.c_str();

    U32 i;
    for (i=0; i<expected_length; ++i)
    {
        F64 value;
        value_string = parseFloat(value_string, &value, 64, encoding);
        if (value_string == nullptr)
        {
            break;
        }
        array[i] = value;
    }
#if LL_DEBUG
    if (i != expected_length)
    {
        LL_DEBUGS() << "LLXMLNode::getDoubleValue() failed for node named '"
            << mName->mString << "' -- expected " << expected_length << " but "
            << "only found " << i << LL_ENDL;
    }
#endif
    return i;
}

U32 LLXMLNode::getStringValue(U32 expected_length, std::string *array)
{
    llassert(array);

    // Can always return any value as a string

    if (mLength > 0 && mLength != expected_length)
    {
        LL_WARNS() << "XMLNode::getStringValue asked for " << expected_length << " elements, while node has " << mLength << LL_ENDL;
        return 0;
    }

    U32 num_returned_strings = 0;

    // Array of strings is whitespace-separated
    const std::string sep(" \n\t");

    std::string::size_type n = 0;
    std::string::size_type m = 0;
    while(true)
    {
        if (num_returned_strings >= expected_length)
        {
            break;
        }
        n = mValue.find_first_not_of(sep, m);
        m = mValue.find_first_of(sep, n);
        if (m == std::string::npos)
        {
            break;
        }
        array[num_returned_strings++] = mValue.substr(n,m-n);
    }
    if (n != std::string::npos && num_returned_strings < expected_length)
    {
        array[num_returned_strings++] = mValue.substr(n);
    }
#if LL_DEBUG
    if (num_returned_strings != expected_length)
    {
        LL_DEBUGS() << "LLXMLNode::getStringValue() failed for node named '"
            << mName->mString << "' -- expected " << expected_length << " but "
            << "only found " << num_returned_strings << LL_ENDL;
    }
#endif

    return num_returned_strings;
}

U32 LLXMLNode::getUUIDValue(U32 expected_length, LLUUID *array)
{
    llassert(array);

    // Check type
    if (mType != TYPE_UUID && mType != TYPE_UNKNOWN)
    {
        return 0;
    }

    const char *value_string = mValue.c_str();

    U32 i;
    for (i=0; i<expected_length; ++i)
    {
        LLUUID uuid_value;
        value_string = skipWhitespace(value_string);

        if (strlen(value_string) < (UUID_STR_LENGTH-1))     /* Flawfinder: ignore */
        {
            break;
        }
        char uuid_string[UUID_STR_LENGTH];      /* Flawfinder: ignore */
        memcpy(uuid_string, value_string, (UUID_STR_LENGTH-1));     /* Flawfinder: ignore */
        uuid_string[(UUID_STR_LENGTH-1)] = 0;

        if (!LLUUID::parseUUID(std::string(uuid_string), &uuid_value))
        {
            break;
        }
        value_string = &value_string[(UUID_STR_LENGTH-1)];
        array[i] = uuid_value;
    }
#if LL_DEBUG
    if (i != expected_length)
    {
        LL_DEBUGS() << "LLXMLNode::getUUIDValue() failed for node named '"
            << mName->mString << "' -- expected " << expected_length << " but "
            << "only found " << i << LL_ENDL;
    }
#endif
    return i;
}

void LLXMLNode::setBoolValue(U32 length, const bool *array)
{
    if (length == 0) return;

    std::string new_value;
    for (U32 pos=0; pos<length; ++pos)
    {
        if (pos > 0)
        {
            new_value = llformat("%s %s", new_value.c_str(), array[pos]?"true":"false");
        }
        else
        {
            new_value = array[pos]?"true":"false";
        }
    }

    mValue = new_value;
    mEncoding = ENCODING_DEFAULT;
    mLength = length;
    mType = TYPE_BOOLEAN;
}

void LLXMLNode::setByteValue(U32 length, const U8* const array, Encoding encoding)
{
    if (length == 0) return;

    std::string new_value;
    if (encoding == ENCODING_DEFAULT || encoding == ENCODING_DECIMAL)
    {
        for (U32 pos=0; pos<length; ++pos)
        {
            if (pos > 0)
            {
                new_value.append(llformat(" %u", array[pos]));
            }
            else
            {
                new_value = llformat("%u", array[pos]);
            }
        }
    }
    if (encoding == ENCODING_HEX)
    {
        for (U32 pos=0; pos<length; ++pos)
        {
            if (pos > 0 && pos % 16 == 0)
            {
                new_value.append(llformat(" %02X", array[pos]));
            }
            else
            {
                new_value.append(llformat("%02X", array[pos]));
            }
        }
    }
    // TODO -- Handle Base32

    mValue = new_value;
    mEncoding = encoding;
    mLength = length;
    mType = TYPE_INTEGER;
    mPrecision = 8;
}


void LLXMLNode::setIntValue(U32 length, const S32 *array, Encoding encoding)
{
    if (length == 0) return;

    std::string new_value;
    if (encoding == ENCODING_DEFAULT || encoding == ENCODING_DECIMAL)
    {
        for (U32 pos=0; pos<length; ++pos)
        {
            if (pos > 0)
            {
                new_value.append(llformat(" %d", array[pos]));
            }
            else
            {
                new_value = llformat("%d", array[pos]);
            }
        }
        mValue = new_value;
    }
    else if (encoding == ENCODING_HEX)
    {
        for (U32 pos=0; pos<length; ++pos)
        {
            if (pos > 0 && pos % 16 == 0)
            {
                new_value.append(llformat(" %08X", ((U32 *)array)[pos]));
            }
            else
            {
                new_value.append(llformat("%08X", ((U32 *)array)[pos]));
            }
        }
        mValue = new_value;
    }
    else
    {
        mValue = new_value;
    }
    // TODO -- Handle Base32

    mEncoding = encoding;
    mLength = length;
    mType = TYPE_INTEGER;
    mPrecision = 32;
}

void LLXMLNode::setUnsignedValue(U32 length, const U32* array, Encoding encoding)
{
    if (length == 0) return;

    std::string new_value;
    if (encoding == ENCODING_DEFAULT || encoding == ENCODING_DECIMAL)
    {
        for (U32 pos=0; pos<length; ++pos)
        {
            if (pos > 0)
            {
                new_value.append(llformat(" %u", array[pos]));
            }
            else
            {
                new_value = llformat("%u", array[pos]);
            }
        }
    }
    if (encoding == ENCODING_HEX)
    {
        for (U32 pos=0; pos<length; ++pos)
        {
            if (pos > 0 && pos % 16 == 0)
            {
                new_value.append(llformat(" %08X", array[pos]));
            }
            else
            {
                new_value.append(llformat("%08X", array[pos]));
            }
        }
        mValue = new_value;
    }
    // TODO -- Handle Base32

    mValue = new_value;
    mEncoding = encoding;
    mLength = length;
    mType = TYPE_INTEGER;
    mPrecision = 32;
}

#if LL_WINDOWS
#define PU64 "I64u"
#else
#define PU64 "llu"
#endif

void LLXMLNode::setLongValue(U32 length, const U64* array, Encoding encoding)
{
    if (length == 0) return;

    std::string new_value;
    if (encoding == ENCODING_DEFAULT || encoding == ENCODING_DECIMAL)
    {
        for (U32 pos=0; pos<length; ++pos)
        {
            if (pos > 0)
            {
                new_value.append(llformat(" %" PU64, array[pos]));
            }
            else
            {
                new_value = llformat("%" PU64, array[pos]);
            }
        }
        mValue = new_value;
    }
    if (encoding == ENCODING_HEX)
    {
        for (U32 pos=0; pos<length; ++pos)
        {
            U32 upper_32 = U32(array[pos]>>32);
            U32 lower_32 = U32(array[pos]&0xffffffff);
            if (pos > 0 && pos % 8 == 0)
            {
                new_value.append(llformat(" %08X%08X", upper_32, lower_32));
            }
            else
            {
                new_value.append(llformat("%08X%08X", upper_32, lower_32));
            }
        }
        mValue = new_value;
    }
    else
    {
        mValue = new_value;
    }
    // TODO -- Handle Base32

    mEncoding = encoding;
    mLength = length;
    mType = TYPE_INTEGER;
    mPrecision = 64;
}

void LLXMLNode::setFloatValue(U32 length, const F32 *array, Encoding encoding, U32 precision)
{
    if (length == 0) return;

    std::string new_value;
    if (encoding == ENCODING_DEFAULT || encoding == ENCODING_DECIMAL)
    {
        std::string format_string;
        if (precision > 0)
        {
            if (precision > 25)
            {
                precision = 25;
            }
            format_string = llformat( "%%.%dg", precision);
        }
        else
        {
            format_string = llformat( "%%g");
        }

        for (U32 pos=0; pos<length; ++pos)
        {
            if (pos > 0)
            {
                new_value.append(" ");
                new_value.append(llformat(format_string.c_str(), array[pos]));
            }
            else
            {
                new_value.assign(llformat(format_string.c_str(), array[pos]));
            }
        }
        mValue = new_value;
    }
    else if (encoding == ENCODING_HEX)
    {
        // the bits of each float; reading the floats through a U32 pointer broke the aliasing rules
        std::vector<U32> bits(length);
        std::transform(array, array + length, bits.begin(), [](F32 value) { return std::bit_cast<U32>(value); });
        setUnsignedValue(length, bits.data(), ENCODING_HEX);
    }
    else
    {
        mValue = new_value;
    }

    mEncoding = encoding;
    mLength = length;
    mType = TYPE_FLOAT;
    mPrecision = 32;
}

void LLXMLNode::setDoubleValue(U32 length, const F64 *array, Encoding encoding, U32 precision)
{
    if (length == 0) return;

    std::string new_value;
    if (encoding == ENCODING_DEFAULT || encoding == ENCODING_DECIMAL)
    {
        std::string format_string;
        if (precision > 0)
        {
            if (precision > 25)
            {
                precision = 25;
            }
            format_string = llformat( "%%.%dg", precision);
        }
        else
        {
            format_string = llformat( "%%g");
        }
        for (U32 pos=0; pos<length; ++pos)
        {
            if (pos > 0)
            {
                new_value.append(" ");
                new_value.append(llformat(format_string.c_str(), array[pos]));
            }
            else
            {
                new_value.assign(llformat(format_string.c_str(), array[pos]));
            }
        }
        mValue = new_value;
    }
    if (encoding == ENCODING_HEX)
    {
        std::vector<U64> bits(length);
        std::transform(array, array + length, bits.begin(), [](F64 value) { return std::bit_cast<U64>(value); });
        setLongValue(length, bits.data(), ENCODING_HEX);
    }
    else
    {
        mValue = new_value;
    }
    // TODO -- Handle Base32

    mEncoding = encoding;
    mLength = length;
    mType = TYPE_FLOAT;
    mPrecision = 64;
}

// static
std::string LLXMLNode::escapeXML(const std::string& xml)
{
    std::string out;
    for (char c : xml)
    {
        // <FS:ND> Skip invalid characters. There a s few more, but those would need inspecting of the UTF-8 sequence.
        // See http://en.wikipedia.org/wiki/Valid_characters_in_XML
        if( c >= 0 && c < 0x20 && c != 0x09 && c != 0x0A && c != 0x0D )
        {
            out.append( "?" );
            continue;
        }
        // </FS:ND>

        switch(c)
        {
        case '"':   out.append("&quot;");   break;
        case '\'':  out.append("&apos;");   break;
        case '&':   out.append("&amp;");    break;
        case '<':   out.append("&lt;");     break;
        case '>':   out.append("&gt;");     break;
        default:    out.push_back(c);       break;
        }
    }
    return out;
}

void LLXMLNode::setStringValue(U32 length, const std::string *strings)
{
    if (length == 0) return;

    std::string new_value;
    for (U32 pos=0; pos<length; ++pos)
    {
        // *NOTE: Do not escape strings here - do it on output
        new_value.append( strings[pos] );
        if (pos < length-1) new_value.append(" ");
    }

    mValue = new_value;
    mEncoding = ENCODING_DEFAULT;
    mLength = length;
    mType = TYPE_STRING;
}

void LLXMLNode::setUUIDValue(U32 length, const LLUUID *array)
{
    if (length == 0) return;

    std::string new_value;
    for (U32 pos=0; pos<length; ++pos)
    {
        new_value.append(array[pos].asString());
        if (pos < length-1) new_value.append(" ");
    }

    mValue = new_value;
    mEncoding = ENCODING_DEFAULT;
    mLength = length;
    mType = TYPE_UUID;
}

void LLXMLNode::setValue(const std::string& value)
{
    if (TYPE_CONTAINER == mType)
    {
        mType = TYPE_UNKNOWN;
    }
    mValue = value;
}

void LLXMLNode::appendValue(std::string_view value)
{
    if (TYPE_CONTAINER == mType)
    {
        mType = TYPE_UNKNOWN;
    }
    mValue.append(value);
}

void LLXMLNode::setDefault(LLXMLNode *default_node)
{
    mDefault = default_node;
}

void LLXMLNode::findDefault(LLXMLNode *defaults_list)
{
    if (defaults_list)
    {
        LLXMLNodeList children;
        defaults_list->getChildren(mName->mString, children);

        LLXMLNodeList::const_iterator children_itr;
        LLXMLNodeList::const_iterator children_end = children.end();
        for (children_itr = children.begin(); children_itr != children_end; ++children_itr)
        {
            LLXMLNode* child = (*children_itr).second;
            if (child->mVersionMajor == mVersionMajor &&
                child->mVersionMinor == mVersionMinor)
            {
                mDefault = child;
                return;
            }
        }
    }
    mDefault = nullptr;
}

bool LLXMLNode::deleteChildren(const std::string& name)
{
    U32 removed_count = 0;
    LLXMLNodeList node_list;
    findName(name, node_list);
    if (!node_list.empty())
    {
        // TODO -- use multimap::find()
        // TODO -- need to watch out for invalid iterators
        LLXMLNodeList::iterator children_itr;
        for (children_itr = node_list.begin(); children_itr != node_list.end(); ++children_itr)
        {
            LLXMLNode* child = (*children_itr).second;
            if (deleteChild(child))
            {
                removed_count++;
            }
        }
    }
    return removed_count > 0;
}

bool LLXMLNode::deleteChildren(LLStringTableEntry* name)
{
    U32 removed_count = 0;
    LLXMLNodeList node_list;
    findName(name, node_list);
    if (!node_list.empty())
    {
        // TODO -- use multimap::find()
        // TODO -- need to watch out for invalid iterators
        LLXMLNodeList::iterator children_itr;
        for (children_itr = node_list.begin(); children_itr != node_list.end(); ++children_itr)
        {
            LLXMLNode* child = (*children_itr).second;
            if (deleteChild(child))
            {
                removed_count++;
            }
        }
    }
    return removed_count > 0;
}

void LLXMLNode::setAttributes(LLXMLNode::ValueType type, U32 precision, LLXMLNode::Encoding encoding, U32 length)
{
    mType = type;
    mEncoding = encoding;
    mPrecision = precision;
    mLength = length;
}

void LLXMLNode::setName(const std::string& name)
{
    setName(gStringTable.addStringEntry(name));
}

void LLXMLNode::setName(LLStringTableEntry* name)
{
    LLXMLNodePtr this_ptr;
    LLXMLNode* old_parent = mParent;
    if (mParent)
    {
        // Held before the parent lets go: when only the parent held references to this node, removeChild deleted it
        // and the rest of the function wrote to freed memory.
        this_ptr = this;
        // we need to remove and re-add to the parent so that
        // the multimap key agrees with this node's name
        mParent->removeChild(this);
    }
    mName = name;
    if (old_parent)
    {
        old_parent->addChild(this_ptr);
    }
}

U32 LLXMLNode::getChildCount() const
{
    if (mChildren.notNull())
    {
        return static_cast<U32>(mChildren->map.size());
    }
    return 0;
}


LLXMLNodePtr LLXMLNode::getFirstChild() const
{
    if (mChildren.isNull()) return nullptr;
    LLXMLNodePtr ret = mChildren->head;
    return ret;
}

LLXMLNodePtr LLXMLNode::getNextSibling() const
{
    LLXMLNodePtr ret = mNext;
    return ret;
}

std::string LLXMLNode::getSanitizedValue() const
{
    if (mIsAttribute)
    {
        return getValue() ;
    }
    else
    {
        return getTextContents();
    }
}


std::string LLXMLNode::getTextContents() const
{
    std::string msg;
    std::string contents = mValue;
    std::string::size_type n = contents.find_first_not_of(" \t\n");
    if (n != std::string::npos && contents[n] == '\"')
    {
        // Case 1: node has quoted text
        S32 num_lines = 0;
        while(true)
        {
            // mContents[n] == '"'
            ++n;
            std::string::size_type t = n;
            std::string::size_type m = 0;
            // fix-up escaped characters
            while(true)
            {
                m = contents.find_first_of("\\\"", t); // find first \ or "
                if ((m == std::string::npos) || (contents[m] == '\"'))
                {
                    break;
                }
                contents.erase(m,1);
                t = m+1;
            }
            if (m == std::string::npos)
            {
                break;
            }
            // mContents[m] == '"'
            num_lines++;
            msg += contents.substr(n,m-n) + "\n";
            n = contents.find('"', m+1);
            if (n == std::string::npos)
            {
                if (num_lines == 1)
                {
                    msg.erase(msg.size()-1); // remove "\n" if only one line
                }
                break;
            }
        }
    }
    else
    {
        // Case 2: node has embedded text (beginning and trailing whitespace trimmed)
        std::string::size_type start = mValue.find_first_not_of(" \t\n");
        if (start != mValue.npos)
        {
            std::string::size_type end = mValue.find_last_not_of(" \t\n");
            if (end != mValue.npos)
            {
                msg = mValue.substr(start, end+1-start);
            }
            else
            {
                msg = mValue.substr(start);
            }
        }
        // Convert any internal CR to LF
        msg = utf8str_removeCRLF(msg);
    }
    return msg;
}

std::string LLXMLNode::getXMLRPCTextContents() const
{
    std::string msg;
    std::string::size_type start = mValue.find_first_not_of(" \t\n");
    if (start != mValue.npos)
    {
        std::string::size_type end = mValue.find_last_not_of(" \t\n");
        if (end != mValue.npos)
        {
            msg = mValue.substr(start, end + 1 - start);
        }
        else
        {
            msg = mValue.substr(start);
        }
    }
    // Convert any internal CR to LF
    msg = utf8str_removeCRLF(msg);
    return msg;
}

void LLXMLNode::setLineNumber(S32 line_number)
{
    mLineNumber = line_number;
}

S32 LLXMLNode::getLineNumber()
{
    return mLineNumber;
}

bool LLXMLNode::parseXmlRpcArrayValue(LLSD& target)
{
    LLXMLNode* datap = getFirstChild().get();
    if (!datap)
    {
        LL_WARNS() << "No inner XML element." << LL_ENDL;
        return false;
    }
    if (!datap->hasName("data"))
    {
        LL_WARNS() << "No inner XML element (<data> expected, got: "
                   << datap->mName->mString << ")" << LL_ENDL;
        return false;
    }
    if (datap->getNextSibling().get())
    {
        LL_WARNS() << "Multiple inner XML elements (single <data> expected)"
                   << LL_ENDL;
        return false;
    }
    for (LLXMLNode* itemp = datap->getFirstChild().get(); itemp;
         itemp = itemp->getNextSibling().get())
    {
        LLSD value;
        if (!itemp->fromXMLRPCValue(value))
        {
            return false;
        }
        target.append(value);
    }
    return true;
}

bool LLXMLNode::parseXmlRpcStructValue(LLSD& target)
{
    std::string name;
    LLSD value;
    for (LLXMLNode* itemp = getFirstChild().get(); itemp;
         itemp = itemp->getNextSibling().get())
    {
        if (!itemp->hasName("member"))
        {
            LL_WARNS() << "Invalid inner XML element (<member> expected, got: <"
                       << itemp->mName->mString << ">" << LL_ENDL;
            return false;
        }
        name.clear();
        value.clear();
        for (LLXMLNode* chilp = itemp->getFirstChild().get(); chilp;
             chilp = chilp->getNextSibling().get())
        {
            if (chilp->hasName("name"))
            {
                name = LLStringFn::xml_decode(chilp->getTextContents());
            }
            else if (!chilp->fromXMLRPCValue(value))
            {
                return false;
            }
        }
        if (name.empty())
        {
            LL_WARNS() << "Empty struct member name" << LL_ENDL;
            return false;
        }
        target.insert(name, value);
    }
    return true;
}

namespace
{
// std::stoi and std::stod throw on text that holds no number or one out of range, and this text comes from the
// server. The same parse (strtol, strtod: leading blanks, a sign, trailing text ignored), refused instead.
bool parse_xmlrpc_int(const std::string& text, S32& value)
{
    const char* begin = text.c_str();
    char* end = nullptr;
    errno = 0;
    const long parsed = strtol(begin, &end, 10);
    if (end == begin || errno == ERANGE || parsed < std::numeric_limits<S32>::min() || parsed > std::numeric_limits<S32>::max())
    {
        return false;
    }
    value = static_cast<S32>(parsed);
    return true;
}

bool parse_xmlrpc_double(const std::string& text, F64& value)
{
    const char* begin = text.c_str();
    char* end = nullptr;
    errno = 0;
    const F64 parsed = strtod(begin, &end);
    if (end == begin || errno == ERANGE)
    {
        return false;
    }
    value = parsed;
    return true;
}
}

bool LLXMLNode::fromXMLRPCValue(LLSD& target)
{
    target.clear();

    if (!hasName("value"))
    {
        LL_WARNS() << "Invalid XML element (<value> expected), got: <"
                   << mName->mString << ">" << LL_ENDL;
        return false;
    }

    LLXMLNode* childp = getFirstChild().get();
    if (!childp)
    {
        LL_WARNS() << "No inner XML element (value type expected)" << LL_ENDL;
        // Value with no type qualifier is treated as string
        target.assign(LLStringFn::xml_decode(getTextContents()));
        return true;
    }

    if (childp->getNextSibling())
    {
        LL_WARNS() << "Multiple inner XML elements (single expected)"
                   << LL_ENDL;
        return false;
    }

    if (childp->hasName("string"))
    {
        target.assign(LLStringFn::xml_decode(childp->getXMLRPCTextContents()));
        return true;
    }

    if (childp->hasName("int") || childp->hasName("i4") || childp->hasName("boolean"))
    {
        S32 value = 0;
        if (!parse_xmlrpc_int(childp->getTextContents(), value))
        {
            LL_WARNS() << "Invalid <" << childp->mName->mString << "> value" << LL_ENDL;
            return false;
        }
        if (childp->hasName("boolean"))
        {
            target.assign(value != 0);
        }
        else
        {
            target.assign(value);
        }
        return true;
    }

    if (childp->hasName("double"))
    {
        F64 value = 0.0;
        if (!parse_xmlrpc_double(childp->getTextContents(), value))
        {
            LL_WARNS() << "Invalid <double> value" << LL_ENDL;
            return false;
        }
        target.assign(value);
        return true;
    }

    if (childp->hasName("dateTime.iso8601"))
    {
        target.assign(LLSD::Date(childp->getTextContents()));
        return true;
    }

    if (childp->hasName("base64"))
    {
        std::string decoded =
            LLBase64::decodeAsString(childp->getTextContents());
        size_t size = decoded.size();
        LLSD::Binary binary(size);
        if (size)
        {
            memcpy((void*)binary.data(), (void*)decoded.data(), size);
        }
        target.assign(binary);
        return true;
    }

    if (childp->hasName("array"))
    {
        if (!childp->parseXmlRpcArrayValue(target))
        {
            target.clear();
            return false;
        }
        return true;
    }

    if (childp->hasName("struct"))
    {
        if (!childp->parseXmlRpcStructValue(target))
        {
            target.clear();
            return false;
        }
        return true;
    }

    LL_WARNS() << "Unknown inner XML element (known value type expected)"
               << LL_ENDL;
    // Value with unknown type qualifier is treated as string
    target.assign(LLStringFn::xml_decode(childp->getTextContents()));
    return true;
}
