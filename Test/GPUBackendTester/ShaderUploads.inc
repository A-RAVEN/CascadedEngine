namespace shader_upload_tests
{
    void CheckMatrices(GPUGraph const& graph, bool vulkan)
    {
        auto const& legacy = graph.GetUploadDataHolder().m_Data;
        auto const& uploads = graph.GetDataTransfers().at(0).m_BufferDataUploads;
        auto const& raw = uploads.at(0).second;
        auto const& typed = uploads.at(1).second;
        size_t stride = vulkan ? 160 : 140;
        if (graph.GetDataTransfers().size() != 1 || uploads.size() != 2 || legacy.size() != 160 ||
            !raw.copied || raw.dataSize != 160 || raw.dataIndex || raw.dstOffset || typed.copied ||
            !typed.storage || typed.storage.get() != typed.pData || typed.dataSize != stride*2 || typed.dstOffset ||
            !uploads[0].first.GetExternalManagedBuffer() || !uploads[1].first.GetExternalManagedBuffer() ||
            uploads[0].first.GetExternalManagedBuffer()->GetDescriptor().stride != 80 ||
            uploads[1].first.GetExternalManagedBuffer()->ShaderStride() != stride)
            throw std::runtime_error("Matrix upload size or ownership mismatch");
        constexpr float input[2][16]{
            {2,3,4,0, 5,6,-7,0, 8,9,11,0, 13,-17,19,1},
            {3,-4,5,0, -6,8,9,0, 11,12,15,0, 16,17,18,1}
        };
        for (int i = 0; i != 2; ++i)
            for (int j = 0; j != 16; ++j)
            {
                auto expected = input[i][(j%4)*4 + j/4];
                if (std::memcmp(legacy.data() + 80*i + j*4, &expected, 4) ||
                    std::memcmp(typed.storage.get() + stride*i + j*4, &expected, 4))
                    throw std::runtime_error("Matrix upload transposed incorrectly");
            }
        std::cout << "[typed] verified legacy and typed matrix uploads" << std::endl;
    }

    void Check(GPUGraph const& graph, bool vulkan)
    {
        if (graph.GetGraphStages().size() != 1 || graph.GetGraphStages().front() != GPUGraph::EGraphStageType::eTransferPass ||
            graph.GetDataTransfers().size() != 1 || graph.PendingUploadBytes())
            throw std::runtime_error("Typed upload stage or pending bytes changed");
        auto const& uploads = graph.GetDataTransfers().front().m_BufferDataUploads;
        auto const& holder = graph.GetUploadDataHolder().m_Data;
        std::array<unsigned char, 8> sentinels{0x12,0x34,0x56,0x78,0x90,0xab,0xcd,0xef};
        if (uploads.size() != 3 || holder.size() != sentinels.size() ||
            !std::equal(sentinels.begin(), sentinels.end(), holder.data()))
            throw std::runtime_error("Failed writer published a record or changed existing bytes");
        auto target = uploads[1].first.GetExternalManagedBuffer();
        size_t stride = vulkan ? 160 : 140;
        if (!target || target->ShaderStride() != stride || target->GetDescriptor().count != 3)
            throw std::runtime_error("Typed upload target mismatch");
        for (size_t i : {0u, 2u})
        {
            auto const& part = uploads[i].second;
            if (uploads[i].first.GetExternalManagedBuffer() != target || !part.copied || part.pData ||
                part.storage || part.dstOffset != i*2 || part.dataIndex != i*2 || part.dataSize != 4)
                throw std::runtime_error("Raw upload order changed");
        }
        auto const& data = uploads[1].second;
        if (data.copied || !data.storage || data.storage.get() != data.pData ||
            data.dataSize != 2*stride || data.dstOffset != stride)
            throw std::runtime_error("Typed upload is not one owned slice");
        std::vector<unsigned char> expected(2*stride, 0);
        for (int i = 0; i < 2; ++i)
        {
            auto put = [&](size_t offset, float value) {
                std::memcpy(expected.data() + stride*i + offset, &value, sizeof(value));
            };
            put(vulkan ? 120 : 112, 10.f+i);
            put(vulkan ? 128 : 116, 20.f+i);
            put(100, 30.f+i);
            put(vulkan ? 152 : 136, 40.f+i);
        }
        if (!std::equal(expected.begin(), expected.end(), data.storage.get()))
            throw std::runtime_error("Typed records, padding or stride changed");
        std::cout << "[typed] verified ordered upload bytes and rollback stride=" << stride << std::endl;
    }
}
