package dummypb

import (
	protoreflect "google.golang.org/protobuf/reflect/protoreflect"
	protoimpl "google.golang.org/protobuf/runtime/protoimpl"
	reflect "reflect"
	sync "sync"
	unsafe "unsafe"
)

const (
	_ = protoimpl.EnforceVersion(20 - protoimpl.MinVersion)

	_ = protoimpl.EnforceVersion(protoimpl.MaxVersion - 20)
)

type EchoRequest struct {
	state         protoimpl.MessageState `protogen:"open.v1"`
	Text          string                 `protobuf:"bytes,1,opt,name=text,proto3" json:"text,omitempty"`
	unknownFields protoimpl.UnknownFields
	sizeCache     protoimpl.SizeCache
}

func (x *EchoRequest) Reset() {
	*x = EchoRequest{}
	mi := &file_dummy_dummy_proto_msgTypes[0]
	ms := protoimpl.X.MessageStateOf(protoimpl.Pointer(x))
	ms.StoreMessageInfo(mi)
}

func (x *EchoRequest) String() string {
	return protoimpl.X.MessageStringOf(x)
}

func (*EchoRequest) ProtoMessage() {}

func (x *EchoRequest) ProtoReflect() protoreflect.Message {
	mi := &file_dummy_dummy_proto_msgTypes[0]
	if x != nil {
		ms := protoimpl.X.MessageStateOf(protoimpl.Pointer(x))
		if ms.LoadMessageInfo() == nil {
			ms.StoreMessageInfo(mi)
		}
		return ms
	}
	return mi.MessageOf(x)
}

func (*EchoRequest) Descriptor() ([]byte, []int) {
	return file_dummy_dummy_proto_rawDescGZIP(), []int{0}
}

func (x *EchoRequest) GetText() string {
	if x != nil {
		return x.Text
	}
	return ""
}

type EchoResponse struct {
	state         protoimpl.MessageState `protogen:"open.v1"`
	Reply         string                 `protobuf:"bytes,1,opt,name=reply,proto3" json:"reply,omitempty"`
	unknownFields protoimpl.UnknownFields
	sizeCache     protoimpl.SizeCache
}

func (x *EchoResponse) Reset() {
	*x = EchoResponse{}
	mi := &file_dummy_dummy_proto_msgTypes[1]
	ms := protoimpl.X.MessageStateOf(protoimpl.Pointer(x))
	ms.StoreMessageInfo(mi)
}

func (x *EchoResponse) String() string {
	return protoimpl.X.MessageStringOf(x)
}

func (*EchoResponse) ProtoMessage() {}

func (x *EchoResponse) ProtoReflect() protoreflect.Message {
	mi := &file_dummy_dummy_proto_msgTypes[1]
	if x != nil {
		ms := protoimpl.X.MessageStateOf(protoimpl.Pointer(x))
		if ms.LoadMessageInfo() == nil {
			ms.StoreMessageInfo(mi)
		}
		return ms
	}
	return mi.MessageOf(x)
}

func (*EchoResponse) Descriptor() ([]byte, []int) {
	return file_dummy_dummy_proto_rawDescGZIP(), []int{1}
}

func (x *EchoResponse) GetReply() string {
	if x != nil {
		return x.Reply
	}
	return ""
}

type InfoRequest struct {
	state         protoimpl.MessageState `protogen:"open.v1"`
	unknownFields protoimpl.UnknownFields
	sizeCache     protoimpl.SizeCache
}

func (x *InfoRequest) Reset() {
	*x = InfoRequest{}
	mi := &file_dummy_dummy_proto_msgTypes[2]
	ms := protoimpl.X.MessageStateOf(protoimpl.Pointer(x))
	ms.StoreMessageInfo(mi)
}

func (x *InfoRequest) String() string {
	return protoimpl.X.MessageStringOf(x)
}

func (*InfoRequest) ProtoMessage() {}

func (x *InfoRequest) ProtoReflect() protoreflect.Message {
	mi := &file_dummy_dummy_proto_msgTypes[2]
	if x != nil {
		ms := protoimpl.X.MessageStateOf(protoimpl.Pointer(x))
		if ms.LoadMessageInfo() == nil {
			ms.StoreMessageInfo(mi)
		}
		return ms
	}
	return mi.MessageOf(x)
}

func (*InfoRequest) Descriptor() ([]byte, []int) {
	return file_dummy_dummy_proto_rawDescGZIP(), []int{2}
}

type InfoResponse struct {
	state         protoimpl.MessageState `protogen:"open.v1"`
	Backend       string                 `protobuf:"bytes,1,opt,name=backend,proto3" json:"backend,omitempty"`
	Core          string                 `protobuf:"bytes,2,opt,name=core,proto3" json:"core,omitempty"`
	Note          string                 `protobuf:"bytes,3,opt,name=note,proto3" json:"note,omitempty"`
	unknownFields protoimpl.UnknownFields
	sizeCache     protoimpl.SizeCache
}

func (x *InfoResponse) Reset() {
	*x = InfoResponse{}
	mi := &file_dummy_dummy_proto_msgTypes[3]
	ms := protoimpl.X.MessageStateOf(protoimpl.Pointer(x))
	ms.StoreMessageInfo(mi)
}

func (x *InfoResponse) String() string {
	return protoimpl.X.MessageStringOf(x)
}

func (*InfoResponse) ProtoMessage() {}

func (x *InfoResponse) ProtoReflect() protoreflect.Message {
	mi := &file_dummy_dummy_proto_msgTypes[3]
	if x != nil {
		ms := protoimpl.X.MessageStateOf(protoimpl.Pointer(x))
		if ms.LoadMessageInfo() == nil {
			ms.StoreMessageInfo(mi)
		}
		return ms
	}
	return mi.MessageOf(x)
}

func (*InfoResponse) Descriptor() ([]byte, []int) {
	return file_dummy_dummy_proto_rawDescGZIP(), []int{3}
}

func (x *InfoResponse) GetBackend() string {
	if x != nil {
		return x.Backend
	}
	return ""
}

func (x *InfoResponse) GetCore() string {
	if x != nil {
		return x.Core
	}
	return ""
}

func (x *InfoResponse) GetNote() string {
	if x != nil {
		return x.Note
	}
	return ""
}

var File_dummy_dummy_proto protoreflect.FileDescriptor

const file_dummy_dummy_proto_rawDesc = "" +
	"\n" +
	"\x11dummy/dummy.proto\x12\x05dummy\"!\n" +
	"\vEchoRequest\x12\x12\n" +
	"\x04text\x18\x01 \x01(\tR\x04text\"$\n" +
	"\fEchoResponse\x12\x14\n" +
	"\x05reply\x18\x01 \x01(\tR\x05reply\"\r\n" +
	"\vInfoRequest\"P\n" +
	"\fInfoResponse\x12\x18\n" +
	"\abackend\x18\x01 \x01(\tR\abackend\x12\x12\n" +
	"\x04core\x18\x02 \x01(\tR\x04core\x12\x12\n" +
	"\x04note\x18\x03 \x01(\tR\x04note27\n" +
	"\x04Echo\x12/\n" +
	"\x04Echo\x12\x12.dummy.EchoRequest\x1a\x13.dummy.EchoResponse27\n" +
	"\x04Info\x12/\n" +
	"\x04Info\x12\x12.dummy.InfoRequest\x1a\x13.dummy.InfoResponseB\x1bZ\x19ctfcup26/l6/dummy/dummypbb\x06proto3"

var (
	file_dummy_dummy_proto_rawDescOnce sync.Once
	file_dummy_dummy_proto_rawDescData []byte
)

func file_dummy_dummy_proto_rawDescGZIP() []byte {
	file_dummy_dummy_proto_rawDescOnce.Do(func() {
		file_dummy_dummy_proto_rawDescData = protoimpl.X.CompressGZIP(unsafe.Slice(unsafe.StringData(file_dummy_dummy_proto_rawDesc), len(file_dummy_dummy_proto_rawDesc)))
	})
	return file_dummy_dummy_proto_rawDescData
}

var file_dummy_dummy_proto_msgTypes = make([]protoimpl.MessageInfo, 4)
var file_dummy_dummy_proto_goTypes = []any{
	(*EchoRequest)(nil),
	(*EchoResponse)(nil),
	(*InfoRequest)(nil),
	(*InfoResponse)(nil),
}
var file_dummy_dummy_proto_depIdxs = []int32{
	0,
	2,
	1,
	3,
	2,
	0,
	0,
	0,
	0,
}

func init() { file_dummy_dummy_proto_init() }
func file_dummy_dummy_proto_init() {
	if File_dummy_dummy_proto != nil {
		return
	}
	type x struct{}
	out := protoimpl.TypeBuilder{
		File: protoimpl.DescBuilder{
			GoPackagePath: reflect.TypeOf(x{}).PkgPath(),
			RawDescriptor: unsafe.Slice(unsafe.StringData(file_dummy_dummy_proto_rawDesc), len(file_dummy_dummy_proto_rawDesc)),
			NumEnums:      0,
			NumMessages:   4,
			NumExtensions: 0,
			NumServices:   2,
		},
		GoTypes:           file_dummy_dummy_proto_goTypes,
		DependencyIndexes: file_dummy_dummy_proto_depIdxs,
		MessageInfos:      file_dummy_dummy_proto_msgTypes,
	}.Build()
	File_dummy_dummy_proto = out.File
	file_dummy_dummy_proto_goTypes = nil
	file_dummy_dummy_proto_depIdxs = nil
}
