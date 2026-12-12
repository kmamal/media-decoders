#ifndef _MEDIA_DECODERS_FILE_LOCK_H_
#define _MEDIA_DECODERS_FILE_LOCK_H_

#include <mutex>

class FileLock {
public:
	explicit FileLock (std::mutex &mutex) : _lock(mutex) {}
	FileLock (const FileLock &) = delete;
	FileLock &operator= (const FileLock &) = delete;

	template <typename F>
	decltype(auto)
	unlocked (F &&f)
	{
		Relock relock(_lock);
		return f();
	}

private:
	class Relock {
	public:
		explicit Relock (std::unique_lock<std::mutex> &lock) : _lock(lock) { _lock.unlock(); }
		~Relock () { _lock.lock(); }

	private:
		std::unique_lock<std::mutex> &_lock;
	};

	std::unique_lock<std::mutex> _lock;
};

#endif // _MEDIA_DECODERS_FILE_LOCK_H_
