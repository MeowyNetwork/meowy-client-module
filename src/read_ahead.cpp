#include "read_ahead.h"

#include <algorithm>
#include <cstring>

namespace read_ahead
{
	Window::Plan Window::Consider(uint64_t offset, uint32_t length)
	{
		if (length == 0 || length > kSmall)
		{
			++passed;
			m_lastEnd = ~0ull;
			m_sequential = false;
			return Plan::Pass;
		}
		const bool follows = offset == m_lastEnd;
		m_sequential = follows;
		m_lastEnd = offset + length;
		const uint64_t end = m_start + m_size;
		// Inside what the window holds; or, when the window reaches the end of the
		// file, any read that starts in it or right at the end (Copy gives fewer
		// bytes, or none, as Windows would).
		if (m_size > 0 && offset >= m_start && (offset + length <= end || (m_atEnd && offset <= end)))
		{
			++served;
			return Plan::Serve;
		}
		// Right where the window ends, or the second small read in a row: read ahead.
		const bool atWindowEnd = m_size > 0 && offset == end;
		if (atWindowEnd || follows)
		{
			++fills;
			return Plan::Fill;
		}
		++passed;
		return Plan::Pass;
	}

	char* Window::Buffer()
	{
		if (m_data.size() != kWindow)
			m_data.assign(kWindow, 0);
		return m_data.data();
	}

	void Window::Filled(uint64_t offset, size_t got)
	{
		m_start = offset;
		m_size = std::min<size_t>(got, kWindow);
		m_atEnd = got < kWindow;
	}

	uint32_t Window::Copy(uint64_t offset, uint32_t length, char* out) const
	{
		if (offset < m_start || offset >= m_start + m_size)
			return 0;   // nothing held there (at the end of the file: nothing left)
		const size_t from = static_cast<size_t>(offset - m_start);
		const size_t n = std::min<size_t>(length, m_size - from);
		std::memcpy(out, m_data.data() + from, n);
		return static_cast<uint32_t>(n);
	}
}
