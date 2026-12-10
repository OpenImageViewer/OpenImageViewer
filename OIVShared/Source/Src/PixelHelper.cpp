#include <OIVShared/PixelHelper.h>

#include <LLUtils/Exception.h>

#include <xxh3.h>

#include <cassert>
#include <bitset>
#include <climits>
#include <cstring>
#include <type_traits>
#include <unordered_set>

namespace OIV
{
#pragma pack(push,1)
    /// <summary>
    /// ValueComparer is an arbirtrary size comparer.
    /// </summary>
    template <size_t size>
    struct ValueComparer
    {
        std::byte x[size];
        bool operator==(const ValueComparer&) const = default;
    };
#pragma pack(pop)

    template <typename T>
    concept PackedPixelKey = std::is_trivially_copyable_v<T> && std::is_standard_layout_v<T> &&
                             std::has_unique_object_representations_v<T> && alignof(T) == 1;
}

namespace std 
{
    /// <summary>
    /// Tempalte specialization for hashing ValueComparer
    /// </summary>
    template <size_t size> struct hash<OIV::ValueComparer<size>>
    {
        size_t operator()(const OIV::ValueComparer<size>& x) const
        {
            return XXH3_64bits(&x, sizeof(x));
        }
    };
}

namespace OIV
{
    namespace
    {
        /// <summary>
        /// Indirect value comparer, stores the address of the value and its size, a total of 72 bits.
        /// Rarely used to save memory when there is texel size which is more than 72 bits.
        /// </summary>
        class ValueIndirectComparer
        {

        public:
            struct Hasher
            {
                size_t operator()(const ValueIndirectComparer& obj) const
                {
                    return obj.hash();
                }
            };

            ValueIndirectComparer(const void* address, uint8_t size) :
                fAddress(address), fSize(size)
            {

            }

            size_t hash() const
            {
                return XXH3_64bits(fAddress, fSize);
            }

            bool operator == (const ValueIndirectComparer& obj) const
            {
                return memcmp(fAddress, obj.fAddress, fSize) == 0;
            }

        private:
            const void* fAddress;
            uint8_t fSize;
        };
    }

    template <typename underlying_type>
    int64_t PixelHelper::GetUniqueColors(const IMCodec::ImageSharedPtr& image, IMCodec::ChannelWidth bpp)
    {
        static_assert(PackedPixelKey<underlying_type>);
        assert(static_cast<size_t>(bpp) == sizeof(underlying_type) * CHAR_BIT);
        std::unordered_set<underlying_type> valueSet(image->GetTotalPixels());

        const uint8_t* baseAddress = reinterpret_cast<const uint8_t*>(image->GetBuffer());
        for (size_t y = 0; y < image->GetHeight(); y++)
        {
            size_t lineOffset = image->GetRowPitchInBytes() * y;
            for (size_t x = 0; x < image->GetWidth(); x++)
            {
                const uint8_t* currentValue = baseAddress + lineOffset + (x * bpp / CHAR_BIT);
                valueSet.insert(*reinterpret_cast<const underlying_type*>(currentValue));
            }
        }

        return valueSet.size();
    }


    int64_t PixelHelper::CountUniqueValues(const IMCodec::ImageSharedPtr& image)
    {
        int64_t numUniqueValues = -1;

        const IMCodec::ChannelWidth bpp = image->GetBitsPerTexel();

        if (bpp % 8 == 0) // if bpp is multiples of 8
        {
            switch (bpp)
            {
            case 0:
                break;
            case 8:
            {
                // An 8-bit texel has only 256 possible values, so a fixed bitmap avoids a pixel-sized hash table.
                std::bitset<256> values;
                const auto* pixels = reinterpret_cast<const uint8_t*>(image->GetBuffer());
                for (size_t y = 0; y < image->GetHeight(); ++y)
                {
                    const auto* row = pixels + y * image->GetRowPitchInBytes();
                    for (size_t x = 0; x < image->GetWidth(); ++x)
                        values.set(row[x]);
                }
                numUniqueValues = static_cast<int64_t>(values.count());
                break;
            }
            case 16:
                numUniqueValues = GetUniqueColors<ValueComparer<16 / CHAR_BIT>>(image, bpp);
                break;
            case 24:
                numUniqueValues = GetUniqueColors<ValueComparer<24 / CHAR_BIT>>(image, bpp);
                break;
            case 32:
                numUniqueValues = GetUniqueColors<ValueComparer<32 / CHAR_BIT>>(image, bpp);
                break;
            case 48:
                numUniqueValues = GetUniqueColors<ValueComparer<48 / CHAR_BIT>>(image, bpp);
                break;
            case 64:
                numUniqueValues = GetUniqueColors<ValueComparer<64 / CHAR_BIT>>(image, bpp);
                break;
            case 72:
                numUniqueValues = GetUniqueColors<ValueComparer<72 / CHAR_BIT>>(image, bpp);
                break;
            case 80:
                numUniqueValues = GetUniqueColors<ValueComparer<80 / CHAR_BIT>>(image, bpp);
                break;
            case 88:
                numUniqueValues = GetUniqueColors<ValueComparer<88 / CHAR_BIT>>(image, bpp);
                break;
            case 96:
                numUniqueValues = GetUniqueColors<ValueComparer<96 / CHAR_BIT>>(image, bpp);
                break;
            case 104:
                numUniqueValues = GetUniqueColors<ValueComparer<104 / CHAR_BIT>>(image, bpp);
                break;
            case 112:
                numUniqueValues = GetUniqueColors<ValueComparer<112 / CHAR_BIT>>(image, bpp);
                break;
            case 120:
                numUniqueValues = GetUniqueColors<ValueComparer<120 / CHAR_BIT>>(image, bpp);
                break;
            case 128:
                numUniqueValues = GetUniqueColors<ValueComparer<128 / CHAR_BIT>>(image, bpp);
                break;
            default:
            {
                // Slower way to count unique values by using additional indirection to access arbitrary memory size.
                // This is a fallback for cases where BPP is different than multiples of 8 till 128 BPP.
                // In practice, execution path should never get here.
                using SetValues = std::unordered_set<ValueIndirectComparer, ValueIndirectComparer::Hasher>;
                SetValues setValues(image->GetTotalPixels());

                const uint8_t* baseAddress = reinterpret_cast<const uint8_t*>(image->GetBuffer());

                for (size_t y = 0; y < image->GetHeight(); y++)
                {
                    size_t lineOffset = image->GetRowPitchInBytes() * y;
                    for (size_t x = 0; x < image->GetWidth(); x++)
                    {
                        const uint8_t* currentValue = baseAddress + lineOffset + (x * bpp / CHAR_BIT);
                        setValues.insert(ValueIndirectComparer(currentValue, bpp / CHAR_BIT));
                    }
                }
                numUniqueValues = setValues.size();
            }
            }
        }
        else
        {
            LL_ERROR(LLUtils::Exception::ErrorCode::NotImplemented, "unsupported bit width, currently only 8 bit and higher image are supported");
        }

        return numUniqueValues;
    }
}
