#include "texturechannelassigncommand.h"

TextureChannelAssignCommand::TextureChannelAssignCommand(
    TextureProjectPtr project,
    TextureChannel channel,
    const ChannelRef& oldRef,
    const ChannelRef& newRef,
    std::function<void()> syncViewer)
    : QUndoCommand("Assign Texture Channel")
    , _project(project)
    , _channel(channel)
    , _oldRef(oldRef)
    , _newRef(newRef)
    , _syncViewer(syncViewer)
{}

void TextureChannelAssignCommand::apply(const ChannelRef& ref)
{
    if (ref.isEmpty())
        _project->textureChannels.remove(_channel);
    else
        _project->textureChannels[_channel] = ref;
    if (_syncViewer)
        _syncViewer();
}

void TextureChannelAssignCommand::redo()
{
    if (_firstRedo) { _firstRedo = false; return; }
    apply(_newRef);
}

void TextureChannelAssignCommand::undo()
{
    apply(_oldRef);
}
